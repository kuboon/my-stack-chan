import AVFoundation

/// TTS with AVSpeechSynthesizer, rendered to buffers rather than played on the iPad.
///
/// write() does not always deliver the empty buffer that marks the end of an utterance, and an
/// utterance that never ends holds every later one behind it: the reply never reaches the
/// StackChan, and the next one does not either. So an utterance also ends on the delegate's
/// didFinish, and one that stops producing audio is given up and the synthesizer replaced.
final class AppleSpeechSynthesizer: NSObject, SpeechSynthesizer, AVSpeechSynthesizerDelegate {
    enum SynthesisError: LocalizedError {
        case stalled

        var errorDescription: String? {
            "音声が作られないまま止まったので、この文は読み上げずに進みます。"
        }
    }

    let name = "AVSpeechSynthesizer"

    /// How long an utterance may go without audio (also before the first) before it is given up.
    static let stallLimit: TimeInterval = 5
    /// After didFinish, how long the last buffers have to arrive before the utterance is ended.
    static let finishGrace: Duration = .milliseconds(300)

    private var synthesizer = AVSpeechSynthesizer()
    private let lock = NSLock()
    private var jobs: [ObjectIdentifier: Job] = [:]

    /// One utterance: its stream, and the converter between callbacks, which arrive on the
    /// synthesizer's queue.
    private final class Job: @unchecked Sendable {
        private let continuation: AsyncThrowingStream<[Int16], Error>.Continuation
        private let lock = NSLock()
        private var converter: PCMConverter?
        private var finished = false
        private var lastAudio = Date()

        init(_ continuation: AsyncThrowingStream<[Int16], Error>.Continuation) {
            self.continuation = continuation
        }

        var isFinished: Bool { lock.withLock { finished } }
        var secondsWithoutAudio: TimeInterval { lock.withLock { Date().timeIntervalSince(lastAudio) } }

        func handle(_ buffer: AVAudioBuffer) {
            guard let pcm = buffer as? AVAudioPCMBuffer, pcm.frameLength > 0 else {
                finish()
                return
            }
            lock.lock()
            defer { lock.unlock() }
            guard !finished else { return }
            lastAudio = Date()
            if converter == nil {
                converter = PCMConverter(from: pcm.format, to: PCMConverter.wireFormat)
            }
            if let converted = converter?.convert(pcm) {
                continuation.yield(PCMConverter.samples(from: converted))
            }
        }

        /// Ends the stream once. Whether this call ended it.
        @discardableResult
        func finish(throwing error: Error? = nil) -> Bool {
            let first = lock.withLock {
                let first = !finished
                finished = true
                return first
            }
            // Outside the lock: finishing runs onTermination, which calls finish() again.
            if first { continuation.finish(throwing: error) }
            return first
        }
    }

    override init() {
        super.init()
        synthesizer.delegate = self
    }

    func synthesize(_ text: String) -> AsyncThrowingStream<[Int16], Error> {
        AsyncThrowingStream { continuation in
            let utterance = AVSpeechUtterance(string: text)
            utterance.voice = AVSpeechSynthesisVoice(language: "ja-JP")
            utterance.rate = AVSpeechUtteranceDefaultSpeechRate
            utterance.pitchMultiplier = 1.3
            let job = Job(continuation)
            let key = ObjectIdentifier(utterance)
            let synthesizer = lock.withLock {
                jobs[key] = job
                return self.synthesizer
            }

            let watchdog = Task { @MainActor [weak self] in
                while !job.isFinished {
                    try? await Task.sleep(for: .milliseconds(500))
                    if Task.isCancelled { return }
                    if job.secondsWithoutAudio > Self.stallLimit, job.finish(throwing: SynthesisError.stalled) {
                        self?.replace(synthesizer)
                    }
                }
            }
            continuation.onTermination = { [weak self] _ in
                watchdog.cancel()
                guard let self else { return }
                _ = self.lock.withLock { self.jobs.removeValue(forKey: key) }
                // The reader went away (the reply was given up): stop the synthesis too, or it
                // would hold the next utterance behind it.
                if job.finish() {
                    Task { @MainActor in self.replace(synthesizer) }
                }
            }

            synthesizer.write(utterance) { buffer in job.handle(buffer) }
        }
    }

    /// Drops a synthesizer that is stuck, so that the next utterance gets a fresh one.
    @MainActor
    private func replace(_ stuck: AVSpeechSynthesizer) {
        let replaced = lock.withLock {
            guard self.synthesizer === stuck else { return false }
            let fresh = AVSpeechSynthesizer()
            fresh.delegate = self
            self.synthesizer = fresh
            return true
        }
        guard replaced else { return }
        stuck.delegate = nil
        stuck.stopSpeaking(at: .immediate)
    }

    // MARK: - AVSpeechSynthesizerDelegate

    func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didFinish utterance: AVSpeechUtterance) {
        end(utterance)
    }

    func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didCancel utterance: AVSpeechUtterance) {
        end(utterance)
    }

    private func end(_ utterance: AVSpeechUtterance) {
        guard let job = lock.withLock({ jobs[ObjectIdentifier(utterance)] }) else { return }
        // The last buffers may still be on their way.
        Task {
            try? await Task.sleep(for: Self.finishGrace)
            job.finish()
        }
    }
}
