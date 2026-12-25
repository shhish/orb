// orb-speechd private pipe protocol, v1. Each frame is kind:u8, id:u32be,
// length:u32be, then exactly length bytes (maximum 4096). ID 0 is reserved.
// Python → Swift: 01 begin, 02 PCM16LE mono 16 kHz (2…1024 bytes), 03 end,
// 04 cancel, 05 speak (rate:u32be, voice byte count:u8, UTF-8 voice then text),
// 06 stop. Other control payloads are empty. Voice is optional (zero bytes).
// Swift → Python: 80 ready (id 0, UTF-8 default voice name), 81 final transcript
// (possibly empty), 82 PCM16LE mono at requested rate (2…1024 bytes), 83 done,
// 84 error (empty). Cancel/stop discard outstanding output and have no reply.
// IDs are unique across STT and TTS within a process. Stdout is frames only.

import AVFoundation
import Foundation
import Speech
import Synchronization

private enum Kind: UInt8 {
    case begin = 1, pcm, end, cancel, speak, stop
    case ready = 0x80, transcript, audio, done, error
}

private enum SpeechFailure: Error {
    case frame, format, synthesis
}

private struct Wire: Sendable {
    let kind: Kind
    let id: UInt32
    let payload: Data

    private static let inputQueue = DispatchQueue(label: "orb-speechd.stdin")
    private static let output = Mutex(())

    static func number(_ data: Data.SubSequence) -> UInt32 {
        data.reduce(0) { ($0 << 8) | UInt32($1) }
    }

    private static func exact(_ count: Int, allowEOF: Bool = false) throws -> Data? {
        var value = Data()
        while value.count < count {
            guard let next = try FileHandle.standardInput.read(upToCount: count - value.count), !next.isEmpty else {
                if value.isEmpty && allowEOF { return nil }
                throw SpeechFailure.frame
            }
            value.append(next)
        }
        return value
    }

    static func read() async throws -> Wire? {
        try await withCheckedThrowingContinuation { continuation in
            // A blocking pipe read occupies a dispatch thread, never a Swift executor.
            inputQueue.async {
                continuation.resume(with: Result {
                    guard let header = try exact(9, allowEOF: true) else { return nil }
                    let length = Int(number(header.suffix(4)))
                    guard let kind = Kind(rawValue: header[0]), length <= 4096,
                          let payload = try exact(length) else { throw SpeechFailure.frame }
                    return Wire(kind: kind, id: number(header[1..<5]), payload: payload)
                })
            }
        }
    }

    static func send(_ kind: Kind, _ id: UInt32, _ payload: Data = Data()) {
        var frame = Data([kind.rawValue])
        withUnsafeBytes(of: id.bigEndian) { frame.append(contentsOf: $0) }
        withUnsafeBytes(of: UInt32(payload.count).bigEndian) { frame.append(contentsOf: $0) }
        frame.append(payload)
        output.withLock { _ in
            // Keep the header and payload indivisible across concurrent producers.
            try? FileHandle.standardOutput.write(contentsOf: frame)
        }
    }

    static func appendPCM(_ bytes: Data, format: AVAudioFormat, to feed: AsyncStream<AnalyzerInput>.Continuation) -> Bool {
        guard let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(bytes.count / 2)),
              let samples = buffer.int16ChannelData?[0] else { return false }
        buffer.frameLength = buffer.frameCapacity
        bytes.copyBytes(to: UnsafeMutableRawBufferPointer(start: samples, count: bytes.count))
        if case .enqueued = feed.yield(AnalyzerInput(buffer: buffer)) { return true }
        return false
    }
}

private struct Capture {
    let analyzer: SpeechAnalyzer
    let feed: AsyncStream<AnalyzerInput>.Continuation
    let task: Task<Void, Never>
}

private func makeTranscriber(_ locale: Locale) -> SpeechTranscriber {
    SpeechTranscriber(locale: locale, transcriptionOptions: [], reportingOptions: [.volatileResults], attributeOptions: [])
}

private func transcribe(_ analyzer: SpeechAnalyzer, _ module: SpeechTranscriber,
                        _ input: AsyncStream<AnalyzerInput>) async throws -> String {
    async let text: String = collectResults(module)
    do {
        if let last = try await analyzer.analyzeSequence(input) {
            try await analyzer.finalizeAndFinish(through: last)
        } else {
            await analyzer.cancelAndFinishNow()
        }
        return try await text
    } catch {
        await analyzer.cancelAndFinishNow()
        throw error
    }
}

private func collectResults(_ module: SpeechTranscriber) async throws -> String {
    var text = ""
    for try await result in module.results where result.isFinal {
        text += String(result.text.characters)
        if text.utf8.count > 4096 { throw SpeechFailure.format }
    }
    return text
}

private struct Utterance {
    let id: UInt32
    let rate: UInt32
    let voice: String
    let text: String

    init?(_ frame: Wire) {
        let data = frame.payload
        guard data.count > 5 else { return nil }
        let rate = Wire.number(data.prefix(4))
        let voiceEnd = 5 + Int(data[4])
        guard (rate == 16000 || rate == 24000), voiceEnd <= data.count, voiceEnd <= 69,
              let voice = String(data: data[5..<voiceEnd], encoding: .utf8),
              let text = String(data: data.suffix(from: voiceEnd), encoding: .utf8),
              !text.isEmpty, text.utf8.count <= 1024 else { return nil }
        self.id = frame.id
        self.rate = rate
        self.voice = voice
        self.text = text
    }

    static var warmup: Utterance {
        Utterance(Wire(kind: .speak, id: 0, payload: Data([0, 0, 62, 128, 0]) + Data("Ready.".utf8)))!
    }
}

private final class ConverterInput: Sendable {
    private let buffer: Mutex<AVAudioPCMBuffer?>

    // AVSpeechSynthesizer owns the callback buffer. Pass a private copy to
    // the converter's sending input block, which may retain what it pulls.
    static func copy(_ source: AVAudioPCMBuffer) throws -> sending AVAudioPCMBuffer {
        var description = source.format.streamDescription.pointee
        let frameLength = source.frameLength
        let planes = UnsafeMutableAudioBufferListPointer(source.mutableAudioBufferList).map { plane in
            plane.mData.map { Data(bytes: $0, count: Int(plane.mDataByteSize)) }
        }
        guard let format = AVAudioFormat(streamDescription: &description),
              let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: frameLength) else {
            throw SpeechFailure.format
        }
        buffer.frameLength = frameLength
        for (plane, dst) in zip(planes, UnsafeMutableAudioBufferListPointer(buffer.mutableAudioBufferList)) {
            guard let plane, let to = dst.mData, plane.count <= dst.mDataByteSize else {
                throw SpeechFailure.format
            }
            plane.copyBytes(to: UnsafeMutableRawBufferPointer(start: to, count: plane.count))
        }
        return buffer
    }

    init(_ buffer: sending AVAudioPCMBuffer?) {
        self.buffer = Mutex(buffer)
    }

    func take() -> sending AVAudioPCMBuffer? {
        buffer.withLock { buffer in
            let value = buffer
            buffer = nil
            return value
        }
    }
}

private final class Render: Sendable {
    private struct State {
        var converter: AVAudioConverter?
        var open = true
        var producedAudio = false
    }

    let id: UInt32
    private let rate: Double
    // Conversion and writes stay in the synthesis callback. Stop takes the
    // same lock, so stale callbacks cannot write audio for a stopped request.
    private let state = Mutex(State())

    init(id: UInt32, rate: UInt32) {
        self.id = id
        self.rate = Double(rate)
    }

    func stop() {
        state.withLock { $0.open = false }
    }

    func accept(_ buffer: AVAudioBuffer) -> Bool? {
        state.withLock { state in
            guard state.open else { return nil }
            do {
                guard let pcm = buffer as? AVAudioPCMBuffer else { throw SpeechFailure.synthesis }
                let ended = pcm.frameLength == 0
                if state.converter == nil && !ended {
                    guard let format = AVAudioFormat(commonFormat: .pcmFormatInt16, sampleRate: rate,
                                                     channels: 1, interleaved: true),
                          let converter = AVAudioConverter(from: pcm.format, to: format) else {
                        throw SpeechFailure.format
                    }
                    state.converter = converter
                }
                if let converter = state.converter {
                    let frames = max(1024, Int(ceil(Double(pcm.frameLength) * rate / pcm.format.sampleRate)) + 128)
                    guard let output = AVAudioPCMBuffer(pcmFormat: converter.outputFormat,
                                                        frameCapacity: AVAudioFrameCount(frames)) else {
                        throw SpeechFailure.format
                    }
                    // Transfer this callback's input once. The converter may pull repeatedly.
                    let input = ConverterInput(ended ? nil : try ConverterInput.copy(pcm))
                    let status = converter.convert(to: output, error: nil) { _, inputStatus in
                        if let buffer = input.take() {
                            inputStatus.pointee = .haveData
                            return buffer
                        }
                        inputStatus.pointee = ended ? .endOfStream : .noDataNow
                        return nil
                    }
                    guard status != .error, let samples = output.int16ChannelData?[0] else {
                        throw SpeechFailure.synthesis
                    }
                    let count = Int(output.frameLength) * 2
                    if count > 0 {
                        state.producedAudio = true
                        if id != 0 {
                            let bytes = UnsafeRawPointer(samples)
                            for offset in stride(from: 0, to: count, by: 1024) {
                                Wire.send(.audio, id, Data(bytes: bytes + offset, count: min(1024, count - offset)))
                            }
                        }
                    }
                }
                if ended {
                    state.open = false
                    return state.producedAudio
                }
                return nil
            } catch {
                state.open = false
                return false
            }
        }
    }
}

// AVSpeechSynthesizer and its controls are kept on the main run loop. Only the
// synchronous, locked Render object is shared with its buffer callback.
@MainActor private final class Speaker {
    private let synth = AVSpeechSynthesizer()
    private let voices = AVSpeechSynthesisVoice.speechVoices()
    private lazy var defaultVoice = voices.filter { $0.language == "en-US" }
        .max { $0.quality.rawValue < $1.quality.rawValue } ?? AVSpeechSynthesisVoice(language: "en-US")

    private var active: Render?
    private var queued: [Utterance] = []
    private var warmed: CheckedContinuation<Bool, Never>?
    var voiceName: String { defaultVoice?.name ?? "" }

    func warm() async -> Bool {
        await withCheckedContinuation {
            warmed = $0
            enqueue(.warmup)
        }
    }

    func enqueue(_ item: Utterance) {
        guard queued.count < 16 else {
            Wire.send(.error, item.id)
            return
        }
        queued.append(item)
        next()
    }

    func stop(_ id: UInt32) {
        queued.removeAll { $0.id == id }
        if let active, active.id == id {
            active.stop()
            self.active = nil
            synth.stopSpeaking(at: .immediate)
            next()
        }
    }

    private func next() {
        guard active == nil, !queued.isEmpty else { return }
        let item = queued.removeFirst()
        let render = Render(id: item.id, rate: item.rate)
        let utterance = AVSpeechUtterance(string: item.text)
        utterance.voice = voices.first { $0.name == item.voice || $0.identifier == item.voice } ?? defaultVoice
        active = render
        synth.write(utterance) { [weak self] buffer in
            if let success = render.accept(buffer) {
                Task { @MainActor in self?.finished(render, success: success) }
            }
        }
    }

    private func finished(_ render: Render, success: Bool) {
        guard active === render else { return }
        active = nil
        if render.id == 0 {
            warmed?.resume(returning: success)
            warmed = nil
        } else {
            Wire.send(success ? .done : .error, render.id)
        }
        next()
    }
}

@main @MainActor private final class SpeechDaemon {
    private let locale: Locale
    private let format: AVAudioFormat
    private let speaker = Speaker()
    private let options = SpeechAnalyzer.Options(priority: .userInitiated, modelRetention: .processLifetime)
    private var captures: [UInt32: Capture] = [:]

    init(locale: Locale, format: AVAudioFormat) {
        self.locale = locale
        self.format = format
    }

    static func main() async {
        do {
            guard let locale = await SpeechTranscriber.supportedLocale(equivalentTo: Locale(identifier: "en_US")),
                  let format = await SpeechAnalyzer.bestAvailableAudioFormat(compatibleWith: [makeTranscriber(locale)]),
                  format.sampleRate == 16000, format.commonFormat == .pcmFormatInt16,
                  format.channelCount == 1 else { throw SpeechFailure.format }
            try await SpeechDaemon(locale: locale, format: format).run()
        } catch {
            // Framing and readiness failures carry no provider payload or paths.
            Wire.send(.error, 0)
        }
    }

    private func run() async throws {
        // Use only the system's already available assets. No status gate or download.
        let module = makeTranscriber(locale)
        let analyzer = SpeechAnalyzer(modules: [module], options: options)
        let (input, feed) = AsyncStream<AnalyzerInput>.makeStream()
        guard Wire.appendPCM(Data(count: 1024), format: format, to: feed) else { throw SpeechFailure.format }
        feed.finish()
        async let warmed = speaker.warm()
        _ = try await transcribe(analyzer, module, input)
        guard await warmed else { throw SpeechFailure.synthesis }
        Wire.send(.ready, 0, Data(speaker.voiceName.utf8))
        while let frame = try await Wire.read() {
            try await handle(frame)
        }
    }

    private func handle(_ frame: Wire) async throws {
        let id = frame.id
        guard id != 0 else { throw SpeechFailure.frame }
        switch frame.kind {
        case .begin:
            guard frame.payload.isEmpty, captures[id] == nil, captures.count < 4 else {
                Wire.send(.error, id)
                return
            }
            let module = makeTranscriber(locale)
            let analyzer = SpeechAnalyzer(modules: [module], options: options)
            let (input, feed) = AsyncStream<AnalyzerInput>.makeStream(bufferingPolicy: .bufferingOldest(256))
            let task = Task {
                let result = try? await transcribe(analyzer, module, input)
                if captures.removeValue(forKey: id) != nil {
                    if let result {
                        Wire.send(.transcript, id, Data(result.utf8))
                    } else {
                        Wire.send(.error, id)
                    }
                }
            }
            captures[id] = Capture(analyzer: analyzer, feed: feed, task: task)

        case .pcm:
            guard let capture = captures[id] else { return }
            if frame.payload.isEmpty || frame.payload.count > 1024 || frame.payload.count % 2 != 0
                || !Wire.appendPCM(frame.payload, format: format, to: capture.feed) {
                await cancel(id)
                Wire.send(.error, id)
            }

        case .end:
            guard frame.payload.isEmpty else { throw SpeechFailure.frame }
            captures[id]?.feed.finish()

        case .cancel:
            guard frame.payload.isEmpty else { throw SpeechFailure.frame }
            await cancel(id)

        case .speak:
            if let item = Utterance(frame) {
                speaker.enqueue(item)
            } else {
                Wire.send(.error, id)
            }

        case .stop:
            guard frame.payload.isEmpty else { throw SpeechFailure.frame }
            speaker.stop(id)

        default:
            throw SpeechFailure.frame
        }
    }

    private func cancel(_ id: UInt32) async {
        if let capture = captures.removeValue(forKey: id) {
            capture.feed.finish()
            capture.task.cancel()
            await capture.analyzer.cancelAndFinishNow()
        }
    }
}
