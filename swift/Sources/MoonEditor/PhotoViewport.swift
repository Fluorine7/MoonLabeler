// SPDX-License-Identifier: GPL-3.0-or-later
import AppKit

/// Accumulate the initial dead zone once per gesture, independent of event frequency.
struct ScrollZoom {
    private var last: TimeInterval?
    private var pending: CGFloat? = 0

    mutating func steps(x: CGFloat, y: CGFloat, precise: Bool, phase: NSEvent.Phase,
                        momentum: NSEvent.Phase, time: TimeInterval) -> CGFloat {
        if !momentum.isEmpty || !phase.intersection([.ended, .cancelled]).isEmpty {
            last = nil
            return 0
        }
        guard precise || !phase.isEmpty else { last = nil; return y }
        let continuing = last.map { time >= $0 && time - $0 <= 0.180 } ?? false
        if phase.contains(.began) || !continuing { pending = 0 }
        last = time
        guard abs(y) > abs(x) else { return 0 }
        guard let distance = pending else { return y / 120 }
        let sum = distance + y
        guard abs(sum) > 12 else { pending = sum; return 0 }
        pending = nil
        return (sum > 0 ? sum - 12 : sum + 12) / 120
    }
}

/// Pan and zoom in photograph coordinates, shared by the editor and DEM preview.
@MainActor
class PhotoViewport: NSView {
    var photo: CGImage? { nil }
    private(set) var scale: CGFloat = 1
    var origin = CGPoint.zero
    var fitsWindow = true
    private var panStart: CGPoint?
    private var panOrigin = CGPoint.zero
    private var scrollZoom = ScrollZoom()
    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    override var wantsDefaultClipping: Bool { true }
    override func layout() { super.layout(); if fitsWindow { fitImage() } }
    func fitImage() {
        guard let image = photo, bounds.width > 0, bounds.height > 0 else { return }
        scale = max(0.01, min((bounds.width - 64) / CGFloat(image.width), (bounds.height - 64) / CGFloat(image.height)))
        origin = CGPoint(x: (bounds.width - CGFloat(image.width) * scale) / 2, y: (bounds.height - CGFloat(image.height) * scale) / 2)
        fitsWindow = true; publishZoom(); needsDisplay = true
    }
    func zoom(to requested: CGFloat, at cursor: CGPoint) {
        guard photo != nil else { return }
        let next = min(max(requested, 0.01), 30), imagePoint = pixel(cursor)
        origin = CGPoint(x: cursor.x - imagePoint.x * next, y: cursor.y - imagePoint.y * next)
        scale = next; fitsWindow = false; publishZoom(); needsDisplay = true
    }
    func pixel(_ point: CGPoint) -> CGPoint { CGPoint(x: (point.x - origin.x) / scale, y: (point.y - origin.y) / scale) }
    func publishZoom() {}
    override func scrollWheel(with event: NSEvent) {
        let steps = scrollZoom.steps(x: event.scrollingDeltaX, y: event.scrollingDeltaY, precise: event.hasPreciseScrollingDeltas,
                                     phase: event.phase, momentum: event.momentumPhase, time: event.timestamp)
        guard steps != 0 else { return }
        zoom(to: scale * pow(1.2, steps), at: convert(event.locationInWindow, from: nil))
    }
    override func magnify(with event: NSEvent) { zoom(to: scale * max(0.1, 1 + event.magnification), at: convert(event.locationInWindow, from: nil)) }
    override func resetCursorRects() { addCursorRect(bounds, cursor: .openHand) }
    override func draw(_ dirtyRect: NSRect) {
        AnnotationRenderer.color("#10151d").setFill(); bounds.fill()
        guard let image = photo, let context = NSGraphicsContext.current?.cgContext else { return }
        context.saveGState(); context.clip(to: bounds)
        context.translateBy(x: origin.x, y: origin.y + CGFloat(image.height) * scale); context.scaleBy(x: scale, y: -scale)
        context.interpolationQuality = .high
        context.draw(image, in: CGRect(x: 0, y: 0, width: image.width, height: image.height)); context.restoreGState()
    }
    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self); panStart = convert(event.locationInWindow, from: nil); panOrigin = origin; NSCursor.closedHand.push()
    }
    override func mouseDragged(with event: NSEvent) {
        guard let start = panStart else { return }
        let point = convert(event.locationInWindow, from: nil)
        origin = CGPoint(x: panOrigin.x + point.x - start.x, y: panOrigin.y + point.y - start.y)
        fitsWindow = false; publishZoom(); needsDisplay = true
    }
    override func mouseUp(with event: NSEvent) { if panStart != nil { NSCursor.pop() }; panStart = nil }
}
