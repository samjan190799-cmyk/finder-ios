import AVFoundation
import SwiftUI

/// Задняя камера: кадры BGRA в портретной ориентации, фонарик и увеличение.
final class Camera: NSObject, AVCaptureVideoDataOutputSampleBufferDelegate {
    enum Failure { case denied, missing }

    let session = AVCaptureSession()
    let queue = DispatchQueue(label: "finder.camera", qos: .userInitiated)
    /// Вызывается на `queue`. Пока кадр обрабатывается, новые пропускаются.
    var onFrame: ((CVPixelBuffer) -> Void)?

    private var device: AVCaptureDevice?
    private var baseZoom: CGFloat = 1

    func start(completion: @escaping (Failure?, _ hasTorch: Bool) -> Void) {
        AVCaptureDevice.requestAccess(for: .video) { granted in
            self.queue.async {
                guard granted else { completion(.denied, false); return }
                if self.device == nil { self.configure() }
                guard let device = self.device else { completion(.missing, false); return }
                if !self.session.isRunning { self.session.startRunning() }
                completion(nil, device.hasTorch)
            }
        }
    }

    func stop() {
        queue.async { if self.session.isRunning { self.session.stopRunning() } }
    }

    private func configure() {
        // Составные камеры сами переключаются на макросъёмку вблизи
        let found = AVCaptureDevice.DiscoverySession(
            deviceTypes: [.builtInTripleCamera, .builtInDualWideCamera, .builtInWideAngleCamera],
            mediaType: .video, position: .back).devices
        guard let camera = found.first, let input = try? AVCaptureDeviceInput(device: camera) else { return }

        session.beginConfiguration()
        defer { session.commitConfiguration() }
        if session.canSetSessionPreset(.hd1920x1080) { session.sessionPreset = .hd1920x1080 }
        guard session.canAddInput(input) else { return }
        session.addInput(input)

        let output = AVCaptureVideoDataOutput()
        output.videoSettings = [kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA]
        output.alwaysDiscardsLateVideoFrames = true
        output.setSampleBufferDelegate(self, queue: queue)
        guard session.canAddOutput(output) else { session.removeInput(input); return }
        session.addOutput(output)
        if let link = output.connection(with: .video) {
            if #available(iOS 17.0, *) {
                if link.isVideoRotationAngleSupported(90) { link.videoRotationAngle = 90 }
            } else if link.isVideoOrientationSupported {
                link.videoOrientation = .portrait
            }
        }

        // У камер со сверхшириком обычный «1×» начинается с точки переключения
        if camera.constituentDevices.first?.deviceType == .builtInUltraWideCamera,
           let first = camera.virtualDeviceSwitchOverVideoZoomFactors.first {
            baseZoom = CGFloat(first.doubleValue)
        }
        device = camera
        applyZoom(1)
        withLock { d in
            if d.isFocusModeSupported(.continuousAutoFocus) { d.focusMode = .continuousAutoFocus }
            if d.isExposureModeSupported(.continuousAutoExposure) { d.exposureMode = .continuousAutoExposure }
        }
    }

    private func withLock(_ change: (AVCaptureDevice) -> Void) {
        guard let device = device, (try? device.lockForConfiguration()) != nil else { return }
        change(device)
        device.unlockForConfiguration()
    }

    private func applyZoom(_ zoom: CGFloat) {
        withLock { d in
            d.videoZoomFactor = min(max(baseZoom * zoom, d.minAvailableVideoZoomFactor), d.maxAvailableVideoZoomFactor)
        }
    }

    func setZoom(_ zoom: CGFloat) { queue.async { self.applyZoom(zoom) } }

    func setTorch(_ on: Bool) {
        queue.async {
            self.withLock { d in
                let mode: AVCaptureDevice.TorchMode = on ? .on : .off
                if d.hasTorch && d.isTorchModeSupported(mode) { d.torchMode = mode }
            }
        }
    }

    func captureOutput(_ output: AVCaptureOutput, didOutput sampleBuffer: CMSampleBuffer, from connection: AVCaptureConnection) {
        if let buffer = CMSampleBufferGetImageBuffer(sampleBuffer) { onFrame?(buffer) }
    }
}

struct CameraPreview: UIViewRepresentable {
    let session: AVCaptureSession

    final class PreviewView: UIView {
        override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }
    }

    func makeUIView(context: Context) -> PreviewView {
        let view = PreviewView()
        view.backgroundColor = .black
        if let layer = view.layer as? AVCaptureVideoPreviewLayer {
            layer.session = session
            layer.videoGravity = .resizeAspectFill
        }
        return view
    }

    func updateUIView(_ view: PreviewView, context: Context) {}
}
