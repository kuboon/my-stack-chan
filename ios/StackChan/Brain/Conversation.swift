import Foundation
import Observation
import StackChanKit
import UIKit

/// Direct mode's brain: hears a recording from the StackChan, thinks of a reply, and sends it back
/// as speech (web/server/docs/protocol.md, "会話の流れ").
@MainActor @Observable
final class Conversation {
    enum Phase: Equatable {
        case idle, listening, thinking, speaking
    }

    struct Line: Identifiable {
        enum Role { case user, stackchan, note, photo }
        let id = UUID()
        let role: Role
        var text = ""
        var image: UIImage?
    }

    /// Whose voice the replies are in.
    enum Voice: String, CaseIterable {
        /// Made on the iPad (`synthesizer`) and streamed.
        case ipad
        /// Made on the StackChan from the text (kome-tts's voice in mame-tts).
        case stackchan

        var label: String {
            switch self {
            case .ipad: "iPad の声"
            case .stackchan: "スタックちゃんの声 (kome-tts)"
            }
        }
    }

    var voice = Voice(rawValue: UserDefaults.standard.string(forKey: Conversation.voiceKey) ?? "") ?? .ipad {
        didSet { UserDefaults.standard.set(voice.rawValue, forKey: Self.voiceKey) }
    }

    private(set) var phase: Phase = .idle
    private(set) var lines: [Line] = []
    private(set) var preparing = false

    // The backends, each behind a protocol so that another can replace it (speech.cpp and the like).
    @ObservationIgnored var recognizer: any SpeechRecognizer = AppleSpeechRecognizer()
    @ObservationIgnored var chat: any ChatModel
    @ObservationIgnored var synthesizer: any SpeechSynthesizer = AppleSpeechSynthesizer()

    @ObservationIgnored private let link: DeviceLink
    @ObservationIgnored private let body: DeviceBody
    @ObservationIgnored private var audio: AsyncStream<[Int16]>.Continuation?
    @ObservationIgnored private var transcription: Task<String, Error>?
    @ObservationIgnored private var speechStarted = false
    /// Samples sent in this reply's speech, to know how long the StackChan has to play it.
    @ObservationIgnored private var spokenSamples = 0
    /// This reply is in the StackChan's own voice: text is sent, `saidCharacters` of it so far.
    @ObservationIgnored private var inOwnVoice = false
    @ObservationIgnored private var saidCharacters = 0
    /// The user knows that this StackChan has no voice of its own (said once).
    @ObservationIgnored private var toldNoOwnVoice = false
    /// The next own-voice report is shown even when all went well (after `tryVoice`).
    @ObservationIgnored private var showsVoiceReport = false
    @ObservationIgnored private var endOfSpeech = EndOfSpeechDetector()
    @ObservationIgnored private var endSent = false
    /// Counts replies; a reply that was given up on (`giveUpAfter`) no longer changes anything.
    @ObservationIgnored private var turn = 0
    /// Waiting for the StackChan's `dance.start` after asking it to dance.
    @ObservationIgnored private var danceAck: CheckedContinuation<Bool, Never>?

    /// How long a reply may take, from the end of the recording to the end of the speech it sends.
    private static let giveUpAfter: Duration = .seconds(60)
    /// How long the StackChan has to answer `dance.start`. Firmware without dancing never does.
    private static let danceAckWait: Duration = .seconds(3)
    /// How much longer than the speech itself `speak.done` may take before the app stops waiting.
    private static let speakDoneMargin: Duration = .seconds(10)
    /// The longest a character may take to make and play in the StackChan's own voice (it plays in
    /// about 0.16 s).
    private static let secondsPerSaidCharacter = 0.5

    private static let voiceKey = "voice"

    init(link: DeviceLink, body: DeviceBody) {
        self.link = link
        self.body = body
        chat = FoundationModelsChat(body: body)
        body.onPhoto = { [weak self] in self?.lines.append(Line(role: .photo, image: $0)) }
        body.onNote = { [weak self] in self?.note($0) }
    }

    /// Downloads the speech model while there is still internet (before joining the StackChan's AP).
    func prepare() async {
        preparing = true
        defer { preparing = false }
        do {
            try await recognizer.prepare()
            note("音声認識の準備ができました。")
        } catch {
            note("音声認識の準備に失敗しました: \(error.localizedDescription)")
        }
        if !chat.isAvailable {
            note("この iPad では \(chat.name) が使えません (Apple Intelligence を有効にしてください)。")
        }
    }

    // MARK: - From the StackChan

    func handle(_ message: DeviceMessage) {
        switch message {
        case .listenStart: startListening()
        case .listenEnd(let heard): finishListening(heard: heard)
        case .speakDone(let own):
            if let own { noteOwnVoice(own) }
            if phase == .speaking {
                phase = .idle
                link.send(.state(thinking: false))
            }
        case .touch(let gesture):
            if phase == .idle, gesture == "tap" { link.send(.face(.happy)) }
        case .wake(let report):
            let score = String(format: "%.2f", report.score)
            if report.woke {
                note("「\(report.kana)」と聞こえたので、聞き始めました (近さ \(score)、CPU \(report.load)%)。")
            } else {
                note("「\(report.kana)」と聞こえました。呼びかけには少し足りません (近さ \(score)、CPU \(report.load)%)。")
            }
        case .danceStart:
            resumeDanceAck(true)
            note("スタックちゃんが踊り始めました。")
        case .danceEnd(let reason):
            switch reason {
            case "quiet": note("拍が聞こえなくなったので、スタックちゃんは踊るのをやめました。")
            case "interrupted": note("話しかけられたので、スタックちゃんは踊るのをやめました。")
            default: note("スタックちゃんは踊るのをやめました。")
            }
        default:
            break
        }
    }

    func handleAudio(_ data: Data) {
        let samples = PCM.samples(from: data)
        audio?.yield(samples)
        // Stop the recording when the speaker has stopped, instead of waiting for a second tap.
        if phase == .listening, !endSent, endOfSpeech.append(samples) != nil {
            endSent = true
            link.send(.listenEnd)
        }
    }

    // MARK: - From the screen

    /// The app's push-to-talk: the StackChan records, and answers with listen.start / listen.end.
    func toggleListening() {
        link.send(phase == .listening ? .listenEnd : .listenStart)
    }

    /// Speaks a sample in the chosen voice.
    func tryVoice() {
        guard phase == .idle, link.isConnected else { return }
        turn += 1
        let thisTurn = turn
        beginReply()
        showsVoiceReport = true
        phase = .speaking
        Task {
            await speak("こんにちは！ぼくはスタックちゃん。この声で話すね。", expression: .happy)
            guard turn == thisTurn, phase == .speaking else { return }
            link.send(.speakEnd)
            waitForSpeakDone(turn: thisTurn)
        }
    }

    func clear() {
        lines.removeAll()
        chat.reset()
    }

    // MARK: -

    private func startListening() {
        guard phase == .idle || phase == .speaking else { return }
        audio?.finish()
        let (stream, continuation) = AsyncStream<[Int16]>.makeStream()
        audio = continuation
        let recognizer = self.recognizer
        transcription = Task { try await recognizer.transcribe(stream) }
        endOfSpeech = EndOfSpeechDetector()
        endSent = false
        phase = .listening
    }

    private func finishListening(heard: HeardCommand?) {
        guard phase == .listening, let transcription else { return }
        audio?.finish()
        audio = nil
        self.transcription = nil
        if let heard, heard.accepted, !heard.names.isEmpty {
            // The StackChan understood a command and already did it (KoeAct-JP): no reply.
            transcription.cancel()
            lines.append(Line(role: .user, text: heard.kana.isEmpty ? "（命令）" : heard.kana))
            note("スタックちゃんが自分で動きました: \(heard.names.joined(separator: "、"))")
            phase = .idle
            return
        }
        phase = .thinking
        link.send(.state(thinking: true))
        turn += 1
        let thisTurn = turn
        let work = Task {
            do {
                let text = try await transcription.value
                await respond(to: text, turn: thisTurn)
            } catch {
                guard turn == thisTurn else { return }
                note("聞き取れませんでした: \(error.localizedDescription)")
                finishWithoutSpeech()
            }
        }
        // Never stay "thinking" (with the talk button off) when a step of the reply hangs.
        Task {
            try? await Task.sleep(for: Self.giveUpAfter)
            guard turn == thisTurn, phase == .thinking else { return }
            turn += 1
            work.cancel()
            note("返事に時間がかかりすぎたので、やめました。もう一度話しかけてください。")
            if speechStarted { link.send(.speakEnd) }
            finishWithoutSpeech()
        }
    }

    private func respond(to text: String, turn thisTurn: Int) async {
        guard !text.isEmpty else {
            finishWithoutSpeech()
            return
        }
        lines.append(Line(role: .user, text: text))

        var parser = ReplyParser()
        var spoken: [String] = []
        beginReply()
        do {
            // The plain requests are done here, not left to the model's tool calls (it sometimes
            // says the tool's name instead of calling it); the model is told what happened.
            let stream: AsyncThrowingStream<String, Error>
            if let intent = SpokenIntent.parse(text) {
                let result = await perform(intent)
                stream = chat.reply(to: "（あなたはいま「\(text)」と頼まれて、\(result)。そのことを短く話して。道具は呼ばなくていい）")
            } else {
                stream = chat.reply(to: text)
            }
            for try await piece in stream {
                for sentence in parser.append(piece) {
                    await speak(sentence, expression: parser.expression)
                    spoken.append(sentence)
                }
            }
            for sentence in parser.finish() {
                await speak(sentence, expression: parser.expression)
                spoken.append(sentence)
            }
        } catch {
            guard turn == thisTurn else { return }
            note("返事を作れませんでした: \(error.localizedDescription)")
            let sorry = "ごめんね、うまく考えられなかった。"
            await speak(sorry, expression: .sad)
            spoken.append(sorry)
        }

        guard turn == thisTurn else { return }
        if !spoken.isEmpty { lines.append(Line(role: .stackchan, text: spoken.joined())) }
        if speechStarted {
            link.send(.speakEnd)
            phase = .speaking  // until speak.done
            waitForSpeakDone(turn: thisTurn)
        } else {
            finishWithoutSpeech()
        }
    }

    /// Does what was asked. Returns what happened, in words for the model.
    private func perform(_ intent: SpokenIntent) async -> String {
        switch intent {
        case .takePhoto:
            return await body.takePhoto() ? "写真を撮った" : "写真を撮れなかった"
        case .look(let direction):
            body.look(direction)
            return "\(direction.rawValue) を向いた"
        case .startDancing:
            body.dance(true)
            if await waitForDanceStart() { return "周りの音楽に合わせて踊り始めた" }
            note("スタックちゃんが踊り始めませんでした。ファームウェアが古いのかもしれません (「…」→「ファームウェアの更新…」)。")
            return "踊ろうとしたけれど、体が応えなかった"
        case .stopDancing:
            body.dance(false)
            return "踊るのをやめた"
        }
    }

    private func beginReply() {
        speechStarted = false
        spokenSamples = 0
        saidCharacters = 0
        inOwnVoice = voice == .stackchan && link.canSay
        showsVoiceReport = false
        if link.canSay { toldNoOwnVoice = false }
        if voice == .stackchan, !link.canSay, !toldNoOwnVoice {
            toldNoOwnVoice = true
            note("このスタックちゃんはまだ自分の声で話せないので、iPad の声で話します。ファームウェアを更新するか (「…」→「ファームウェアの更新…」)、つなぎ直してみてください。")
        }
    }

    /// Sends one sentence as speech. The first one opens the speech: expression, then speak.start.
    private func speak(_ sentence: String, expression: FaceExpression?) async {
        if !speechStarted {
            if let expression { link.send(.face(expression)) }
            link.send(.speakStart(text: sentence, ownVoice: inOwnVoice))
            speechStarted = true
        }
        if inOwnVoice {
            saidCharacters += sentence.count
            link.send(.say(text: sentence))
            return
        }
        do {
            for try await samples in synthesizer.synthesize(sentence) {
                spokenSamples += samples.count
                link.sendAudio(PCM.data(from: samples))
            }
        } catch {
            note("読み上げに失敗しました: \(error.localizedDescription)")
        }
    }

    /// Never stays "speaking" (with the talk button off) when `speak.done` does not come.
    private func waitForSpeakDone(turn thisTurn: Int) {
        let speech = Duration.seconds(
            inOwnVoice
                ? Double(saidCharacters) * Self.secondsPerSaidCharacter
                : Double(spokenSamples) / Double(PCM.sampleRate))
        Task {
            try? await Task.sleep(for: speech + Self.speakDoneMargin)
            guard turn == thisTurn, phase == .speaking else { return }
            note("スタックちゃんから話し終わりの知らせが来なかったので、待つのをやめました。")
            finishWithoutSpeech()
        }
    }

    private func noteOwnVoice(_ report: OwnVoiceReport) {
        defer { showsVoiceReport = false }
        if let error = report.error {
            note("スタックちゃんが自分の声を作れませんでした (\(error))。「…」の「声」で iPad の声に戻せます。")
        } else if showsVoiceReport {
            let length = String(format: "%.1f", Double(report.audioMs) / 1000)
            let took = String(format: "%.1f", Double(report.synthMs) / 1000)
            note("\(length) 秒の声を \(took) 秒で作りました (最初の音まで \(report.firstMs) ms、内部メモリの空き最少 \(report.internalMin / 1024) KB)。")
        }
    }

    /// Whether the StackChan answered `dance.start` in time.
    private func waitForDanceStart() async -> Bool {
        resumeDanceAck(false)
        return await withCheckedContinuation { continuation in
            danceAck = continuation
            Task {
                try? await Task.sleep(for: Self.danceAckWait)
                self.resumeDanceAck(false)
            }
        }
    }

    private func resumeDanceAck(_ started: Bool) {
        danceAck?.resume(returning: started)
        danceAck = nil
    }

    private func finishWithoutSpeech() {
        phase = .idle
        link.send(.state(thinking: false))
    }

    private func note(_ text: String) {
        lines.append(Line(role: .note, text: text))
    }
}
