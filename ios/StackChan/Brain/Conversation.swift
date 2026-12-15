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
    @ObservationIgnored private var endOfSpeech = EndOfSpeechDetector()
    @ObservationIgnored private var endSent = false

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
        case .speakDone:
            if phase == .speaking {
                phase = .idle
                link.send(.state(thinking: false))
            }
        case .touch(let gesture):
            if phase == .idle, gesture == "tap" { link.send(.face(.happy)) }
        case .danceStart: note("スタックちゃんが踊り始めました。")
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
        Task {
            do {
                let text = try await transcription.value
                await respond(to: text)
            } catch {
                note("聞き取れませんでした: \(error.localizedDescription)")
                finishWithoutSpeech()
            }
        }
    }

    private func respond(to text: String) async {
        guard !text.isEmpty else {
            finishWithoutSpeech()
            return
        }
        lines.append(Line(role: .user, text: text))

        var parser = ReplyParser()
        var spoken: [String] = []
        speechStarted = false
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
            note("返事を作れませんでした: \(error.localizedDescription)")
            let sorry = "ごめんね、うまく考えられなかった。"
            await speak(sorry, expression: .sad)
            spoken.append(sorry)
        }

        if !spoken.isEmpty { lines.append(Line(role: .stackchan, text: spoken.joined())) }
        if speechStarted {
            link.send(.speakEnd)
            phase = .speaking  // until speak.done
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
            return "周りの音楽に合わせて踊り始めた"
        case .stopDancing:
            body.dance(false)
            return "踊るのをやめた"
        }
    }

    /// Sends one sentence as speech. The first one opens the speech: expression, then speak.start.
    private func speak(_ sentence: String, expression: FaceExpression?) async {
        if !speechStarted {
            if let expression { link.send(.face(expression)) }
            link.send(.speakStart(text: sentence))
            speechStarted = true
        }
        do {
            for try await samples in synthesizer.synthesize(sentence) {
                link.sendAudio(PCM.data(from: samples))
            }
        } catch {
            note("読み上げに失敗しました: \(error.localizedDescription)")
        }
    }

    private func finishWithoutSpeech() {
        phase = .idle
        link.send(.state(thinking: false))
    }

    private func note(_ text: String) {
        lines.append(Line(role: .note, text: text))
    }
}
