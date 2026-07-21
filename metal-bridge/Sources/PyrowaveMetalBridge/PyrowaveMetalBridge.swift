import CoreVideo
import Foundation
import PyrowaveKit

private final class BridgeState: @unchecked Sendable {
    let lock = NSLock()
    var lastCreateError = ""
}

private let bridgeState = BridgeState()

private func copyCString(_ text: String, to destination: UnsafeMutablePointer<CChar>?, capacity: Int) -> Int {
    let bytes = Array(text.utf8CString)
    guard let destination, capacity > 0 else { return bytes.count }

    let copyCount = min(bytes.count, capacity)
    destination.update(from: bytes, count: copyCount)
    destination[copyCount - 1] = 0
    return bytes.count
}

private struct BridgeDecodeMetrics {
    let outputAcquisitionMilliseconds: Double
    let textureCreationMilliseconds: Double
    let packetParseMilliseconds: Double
    let metalDecodeMilliseconds: Double
    let totalMilliseconds: Double
}

private struct InFlightDecode {
    let submission: PyrowaveContiguousDecodeSubmission
    let outputAcquisitionMilliseconds: Double
    let submittedAt: CFAbsoluteTime
}

private final class DecoderBox {
    private static let maximumInFlightFrames = 3

    let codec: PyrowaveCodec
    let outputPool: CVPixelBufferPool
    var pendingFrame: Data?
    var inFlight = [InFlightDecode]()
    var lastMetrics: BridgeDecodeMetrics?
    var lastError = ""

    init(width: Int, height: Int, chroma: ChromaSubsampling) throws {
        codec = try PyrowaveCodec()

        let poolAttributes = [
            kCVPixelBufferPoolMinimumBufferCountKey as String: 3
        ] as CFDictionary
        let pixelBufferAttributes = [
            kCVPixelBufferWidthKey as String: width,
            kCVPixelBufferHeightKey as String: height,
            kCVPixelBufferPixelFormatTypeKey as String:
                (chroma == .yuv444 ?
                    // CoreVideo exposes a full-range 4:4:4 constant, but does
                    // not create a pool for it on current macOS. The pixel
                    // format only defines the IOSurface layout here; Moonlight
                    // supplies the actual full-range metadata to Metal via the
                    // AVFrame.
                    kCVPixelFormatType_444YpCbCr8BiPlanarVideoRange :
                    kCVPixelFormatType_420YpCbCr8BiPlanarFullRange),
            kCVPixelBufferMetalCompatibilityKey as String: true,
            kCVPixelBufferIOSurfacePropertiesKey as String: [:]
        ] as CFDictionary
        var pool: CVPixelBufferPool?
        let status = CVPixelBufferPoolCreate(nil, poolAttributes, pixelBufferAttributes, &pool)
        guard status == kCVReturnSuccess, let pool else {
            throw NSError(
                domain: "PyrowaveMetalBridge",
                code: Int(status),
                userInfo: [NSLocalizedDescriptionKey: "failed to create Metal output pool: \(status)"]
            )
        }
        outputPool = pool
    }

    func reapCompletedDecodes() {
        var remaining = [InFlightDecode]()
        remaining.reserveCapacity(inFlight.count)
        for decode in inFlight {
            guard decode.submission.isCompleted else {
                remaining.append(decode)
                continue
            }
            lastMetrics = BridgeDecodeMetrics(
                outputAcquisitionMilliseconds: decode.outputAcquisitionMilliseconds,
                textureCreationMilliseconds: decode.submission.textureCreationMilliseconds,
                packetParseMilliseconds: decode.submission.packetParseMilliseconds,
                metalDecodeMilliseconds: decode.submission.gpuExecutionMilliseconds ?? 0,
                totalMilliseconds: (CFAbsoluteTimeGetCurrent() - decode.submittedAt) * 1_000.0
            )
        }
        inFlight = remaining
    }

    var hasSubmissionCapacity: Bool {
        reapCompletedDecodes()
        return inFlight.count < Self.maximumInFlightFrames
    }

    func drain() {
        for decode in inFlight {
            decode.submission.waitUntilCompleted()
        }
        reapCompletedDecodes()
    }

    func fail(at stage: String) -> Int32 {
        lastError = "native GPU decode failed at stage: \(stage)"
        return -1
    }
}

private func decoderBox(_ opaque: UnsafeMutableRawPointer?) -> DecoderBox? {
    guard let opaque else { return nil }
    return Unmanaged<DecoderBox>.fromOpaque(opaque).takeUnretainedValue()
}

@_cdecl("pyrowave_metal_api_version")
public func pyrowaveMetalApiVersion() -> UInt32 {
    4
}

@_cdecl("pyrowave_metal_decoder_create")
public func pyrowaveMetalDecoderCreate(
    _ width: Int32,
    _ height: Int32,
    _ chromaValue: Int32
) -> UnsafeMutableRawPointer? {
    guard let chroma = ChromaSubsampling(rawValue: UInt8(clamping: chromaValue)),
          width > 0,
          height > 0,
          width % Int32(chroma.chromaDivisor) == 0,
          height % Int32(chroma.chromaDivisor) == 0 else {
        return nil
    }

    do {
        let box = try DecoderBox(width: Int(width), height: Int(height), chroma: chroma)
        bridgeState.lock.withLock {
            bridgeState.lastCreateError = ""
        }
        return Unmanaged.passRetained(box).toOpaque()
    } catch {
        bridgeState.lock.withLock {
            bridgeState.lastCreateError = String(describing: error)
        }
        return nil
    }
}

@_cdecl("pyrowave_metal_last_create_error")
public func pyrowaveMetalLastCreateError(
    _ destination: UnsafeMutablePointer<CChar>?,
    _ capacity: Int
) -> Int {
    bridgeState.lock.withLock {
        copyCString(bridgeState.lastCreateError, to: destination, capacity: capacity)
    }
}

@_cdecl("pyrowave_metal_decoder_destroy")
public func pyrowaveMetalDecoderDestroy(_ opaque: UnsafeMutableRawPointer?) {
    guard let opaque else { return }
    let box = Unmanaged<DecoderBox>.fromOpaque(opaque).takeRetainedValue()
    box.drain()
}

@_cdecl("pyrowave_metal_decoder_clear")
public func pyrowaveMetalDecoderClear(_ opaque: UnsafeMutableRawPointer?) {
    guard let box = decoderBox(opaque) else { return }
    box.pendingFrame = nil
    box.lastError = ""
}

@_cdecl("pyrowave_metal_decoder_push_packet")
public func pyrowaveMetalDecoderPushPacket(
    _ opaque: UnsafeMutableRawPointer?,
    _ bytes: UnsafePointer<UInt8>?,
    _ byteCount: Int
) -> Int32 {
    guard let box = decoderBox(opaque), let bytes, byteCount > 0 else {
        return -1
    }

    // Copy only the compressed packet bytes. Pixel planes never enter CPU
    // memory; owning this small input also isolates Swift from C++ lifetimes.
    box.pendingFrame = Data(bytes: bytes, count: byteCount)
    return 0
}

@_cdecl("pyrowave_metal_decoder_is_ready")
public func pyrowaveMetalDecoderIsReady(_ opaque: UnsafeMutableRawPointer?) -> Int32 {
    guard let box = decoderBox(opaque) else { return 0 }
    return box.pendingFrame?.isEmpty == false ? 1 : 0
}

@_cdecl("pyrowave_metal_decoder_submit_nv12")
public func pyrowaveMetalDecoderSubmitNV12(
    _ opaque: UnsafeMutableRawPointer?,
    _ outputPixelBuffer: UnsafeMutablePointer<UnsafeMutableRawPointer?>?,
    _ outputCompletionEvent: UnsafeMutablePointer<UnsafeMutableRawPointer?>?,
    _ outputCompletionValue: UnsafeMutablePointer<UInt64>?
) -> Int32 {
    outputPixelBuffer?.pointee = nil
    outputCompletionEvent?.pointee = nil
    outputCompletionValue?.pointee = 0
    guard let box = decoderBox(opaque), let frameData = box.pendingFrame else { return -1 }
    guard box.hasSubmissionCapacity else {
        box.lastError = "native GPU decode queue is full"
        return 1
    }

    let acquisitionStart = CFAbsoluteTimeGetCurrent()
    var pixelBuffer: CVPixelBuffer?
    let status = CVPixelBufferPoolCreatePixelBuffer(nil, box.outputPool, &pixelBuffer)
    guard status == kCVReturnSuccess, let pixelBuffer else {
        box.lastError = "failed to acquire Metal output: \(status)"
        return -1
    }
    let acquisitionEnd = CFAbsoluteTimeGetCurrent()
    let encodedFrame = EncodedFrame(data: frameData)
    guard let submission = box.codec.submitContiguousFrameNoThrow(
        encodedFrame,
        to: pixelBuffer
    ) else {
        box.lastError = "native GPU decode failed"
        return -1
    }

    box.inFlight.append(InFlightDecode(
        submission: submission,
        outputAcquisitionMilliseconds: (acquisitionEnd - acquisitionStart) * 1_000.0,
        submittedAt: acquisitionStart
    ))
    box.pendingFrame = nil
    box.lastError = ""
    outputPixelBuffer?.pointee = Unmanaged.passRetained(pixelBuffer).toOpaque()
    outputCompletionEvent?.pointee = Unmanaged.passUnretained(
        submission.completionEvent as AnyObject
    ).toOpaque()
    outputCompletionValue?.pointee = submission.completionValue
    return 0
}

@_cdecl("pyrowave_metal_decoder_last_metrics")
public func pyrowaveMetalDecoderLastMetrics(
    _ opaque: UnsafeMutableRawPointer?,
    _ outputAcquisitionMilliseconds: UnsafeMutablePointer<Double>?,
    _ textureCreationMilliseconds: UnsafeMutablePointer<Double>?,
    _ packetParseMilliseconds: UnsafeMutablePointer<Double>?,
    _ metalDecodeMilliseconds: UnsafeMutablePointer<Double>?,
    _ totalMilliseconds: UnsafeMutablePointer<Double>?
) {
    guard let box = decoderBox(opaque), let metrics = box.lastMetrics else { return }
    outputAcquisitionMilliseconds?.pointee = metrics.outputAcquisitionMilliseconds
    textureCreationMilliseconds?.pointee = metrics.textureCreationMilliseconds
    packetParseMilliseconds?.pointee = metrics.packetParseMilliseconds
    metalDecodeMilliseconds?.pointee = metrics.metalDecodeMilliseconds
    totalMilliseconds?.pointee = metrics.totalMilliseconds
}

@_cdecl("pyrowave_metal_pixel_buffer_release")
public func pyrowaveMetalPixelBufferRelease(_ opaque: UnsafeMutableRawPointer?) {
    guard let opaque else { return }
    Unmanaged<CVPixelBuffer>.fromOpaque(opaque).release()
}

@_cdecl("pyrowave_metal_decoder_last_error")
public func pyrowaveMetalDecoderLastError(
    _ opaque: UnsafeMutableRawPointer?,
    _ destination: UnsafeMutablePointer<CChar>?,
    _ capacity: Int
) -> Int {
    guard let box = decoderBox(opaque) else { return 0 }
    return copyCString(box.lastError, to: destination, capacity: capacity)
}
