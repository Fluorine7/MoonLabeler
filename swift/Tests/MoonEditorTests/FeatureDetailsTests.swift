// SPDX-License-Identifier: GPL-3.0-or-later
import AppKit
import XCTest
@testable import MoonCore
@testable import MoonEditor

final class FeatureDetailsTests: XCTestCase {
    func testTaiwanInterfaceKeepsFilenamesAndUsesTheLongestTerm() {
        for (source, expected) in [
            ("显示蒙版", "顯示遮罩"), ("撤销", "復原"), ("软件设置", "軟體設定"),
            ("拾取屏幕颜色", "選取螢幕顏色"), ("添加到自定义颜色", "新增到自訂顏色"),
            ("重置手工编辑", "重設手動編輯"), ("受光阈值", "受光門檻"),
            ("网格不透明度", "格線不透明度"), ("匹配当前照片", "比對目前照片"),
            ("打开 /tmp/原图/保存.jpg", "開啟 /tmp/原图/保存.jpg"),
            ("保存 原图.moonswift", "儲存 原图.moonswift"),
            ("支持度", "支持度"), ("沿地形排列名称", "沿地形排列名稱"),
            ("新窗口启动失败（退出代码 {code}）。启动日志：{path}", "新視窗啟動失敗（結束代碼 {code}）。啟動記錄檔：{path}")
        ] {
            XCTAssertEqual(InterfaceText.translate(source, language: "繁體中文"), expected, source)
        }
        XCTAssertEqual(ChineseConversion.traditional("湿岩"), "濕岩")
    }

    func testPreciseZoomFiltersDriftAndMomentumAndUsesDistance() {
        var zoom = ScrollZoom()
        func scroll(_ y: CGFloat, x: CGFloat = 0, phase: NSEvent.Phase = .changed,
                    momentum: NSEvent.Phase = [], time: TimeInterval = 0) -> CGFloat {
            zoom.steps(x: x, y: y, precise: true, phase: phase, momentum: momentum, time: time)
        }
        XCTAssertEqual(scroll(2, x: 26), 0)
        XCTAssertEqual(scroll(6, phase: .began), 0)
        XCTAssertEqual(scroll(6), 0)
        XCTAssertEqual(scroll(48), 0.4, accuracy: 1e-9)
        XCTAssertEqual(scroll(80, momentum: .changed), 0)
        XCTAssertEqual(scroll(120, phase: .ended), 0)
        let fine = (0..<30).reduce(CGFloat.zero) { result, _ in result + scroll(-2) }
        XCTAssertEqual(fine, -0.4, accuracy: 1e-9)
        XCTAssertEqual(scroll(6, phase: [], time: 1), 0)
        XCTAssertEqual(scroll(8, phase: [], time: 2), 0)
        XCTAssertEqual(scroll(6, phase: [], time: 2.01), 2.0 / 120, accuracy: 1e-9)
        XCTAssertEqual(zoom.steps(x: 0, y: 1, precise: false, phase: [], momentum: [], time: 3), 1)
        XCTAssertEqual(zoom.steps(x: 0, y: -0.25, precise: false, phase: [], momentum: [], time: 4), -0.25)
    }

    func testRenamedLabelsShowOfficialDataOnlyOnRequest() async throws {
        try await MainActor.run {
            _ = NSApplication.shared
            let model = EditorModel()
            model.uiLanguage = "English"
            let crater = Annotation(featureID: "10033", text: "Edited caption", anchor: PixelPoint(20, 70), position: PixelPoint(60, 100))
            let site = Annotation(featureID: "landing:apollo-11", text: "My landing label", anchor: PixelPoint(20, 90), position: PixelPoint(30, 160))
            var document = MoonDocument(imagePath: "example.png")
            document.imageWidth = 500; document.imageHeight = 240; document.annotations = [crater, site]
            model.document = document; model.markClean()
            defer { model.featureDetailsWindow?.close() }
            model.selectedID = crater.id
            XCTAssertNil(model.featureDetailsWindow)
            model.showFeatureDetails(model.selectedAnnotation)
            let first = try XCTUnwrap(model.featureDetailsWindow)
            XCTAssertTrue(first.window?.isVisible == true)
            XCTAssertGreaterThan(first.window?.frame.height ?? 0, 220)
            XCTAssertNil(NSApp.modalWindow)
            XCTAssertEqual(first.info.caption, "Hommel C")
            let fields = Dictionary(uniqueKeysWithValues: first.info.facts)
            XCTAssertEqual(fields["Parent crater"], "Hommel")
            XCTAssertEqual(fields["Catalogue diameter"], "51.41 km")
            XCTAssertEqual(fields["Centre coordinates"], "54.91° S   29.82° E")
            XCTAssertEqual(fields["IAU approval year"], "2006")
            XCTAssertTrue(first.info.details.origin?.hasPrefix("Johann;") == true)
            model.selectedID = site.id
            XCTAssertTrue(model.featureDetailsWindow === first)
            model.showFeatureDetails(model.selectedAnnotation)
            XCTAssertFalse(first.window?.isVisible == true)
            let second = try XCTUnwrap(model.featureDetailsWindow)
            let landing = Dictionary(uniqueKeysWithValues: second.info.facts)
            XCTAssertEqual(second.info.caption, "Apollo 11")
            XCTAssertEqual(landing["Landing date (UTC)"], "1969-07-20")
            XCTAssertFalse(landing.keys.contains("Catalogue diameter"))
            XCTAssertFalse(landing.keys.contains("IAU approval year"))
            XCTAssertFalse(model.dirty)
            XCTAssertEqual(model.document, document)
            second.close()
            XCTAssertNil(model.featureDetailsWindow)
        }
    }

    func testCanvasDetailsRequireCompletedClicksAndRespectToolModes() async throws {
        try await MainActor.run {
            _ = NSApplication.shared
            let model = EditorModel()
            model.uiLanguage = "简体中文"; model.panelTab = 1
            let label = Annotation(featureID: "10033", text: "Hommel C", anchor: PixelPoint(20, 50), position: PixelPoint(70, 90))
            var document = MoonDocument(imagePath: "example.png")
            document.imageWidth = 400; document.imageHeight = 240; document.annotations = [label]
            model.document = document; model.markClean()
            model.image = PhotoPixels(width: 400, height: 240, rgba: [UInt8](repeating: 100, count: 400 * 240 * 4)).cgImage
            let frame = NSRect(x: 0, y: 0, width: 400, height: 240)
            let window = NSWindow(contentRect: frame, styleMask: [.titled], backing: .buffered, defer: false)
            window.isReleasedWhenClosed = false
            let canvas = MoonCanvas(frame: frame)
            window.contentView = canvas; canvas.model = model; canvas.zoom(to: 1, at: .zero); canvas.origin = .zero
            defer { model.featureDetailsWindow?.close(); window.close() }
            let box = SceneRenderer.labelBounds(label, document: document)
            @MainActor func event(_ type: NSEvent.EventType, dx: CGFloat = 0) throws -> NSEvent {
                let point = canvas.convert(NSPoint(x: box.midX + dx, y: box.midY), to: nil)
                return try XCTUnwrap(NSEvent.mouseEvent(with: type, location: point, modifierFlags: [], timestamp: 0,
                    windowNumber: window.windowNumber, context: nil, eventNumber: 0, clickCount: 1, pressure: 1))
            }
            canvas.mouseDown(with: try event(.leftMouseDown))
            canvas.mouseUp(with: try event(.leftMouseUp))
            XCTAssertNil(model.featureDetailsWindow)
            model.toggleFeaturePick()
            canvas.mouseDown(with: try event(.leftMouseDown))
            canvas.mouseDragged(with: try event(.leftMouseDragged, dx: 30))
            canvas.mouseDragged(with: try event(.leftMouseDragged))
            canvas.mouseUp(with: try event(.leftMouseUp))
            XCTAssertEqual(model.canvasTool, .featureDetails); XCTAssertNil(model.featureDetailsWindow)
            let esc = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: window.windowNumber,
                context: nil, characters: "\u{1b}", charactersIgnoringModifiers: "\u{1b}", isARepeat: false, keyCode: 53))
            canvas.keyDown(with: esc)
            XCTAssertEqual(model.canvasTool, .pan)
            model.toggleFeaturePick()
            canvas.mouseDown(with: try event(.leftMouseDown))
            XCTAssertNil(model.featureDetailsWindow)
            canvas.mouseUp(with: try event(.leftMouseUp))
            XCTAssertEqual(model.featureDetailsWindow?.info.details.feature.id, "10033")
            XCTAssertEqual(model.canvasTool, .pan)
            model.featureDetailsWindow?.close()
            let menu = canvas.detailsMenu(for: label)
            XCTAssertEqual(menu.items.map(\.title), ["查看地形介绍"])
            XCTAssertNil(model.featureDetailsWindow)
            menu.performActionForItem(at: 0)
            XCTAssertEqual(model.featureDetailsWindow?.info.details.feature.id, "10033")
            model.featureDetailsWindow?.close()
            model.toggleFeaturePick(); model.showAnnotations = false
            XCTAssertEqual(model.canvasTool, .pan)
            model.toggleFeaturePick()
            XCTAssertEqual(model.status, "请先生成并显示地名标注。")
            model.showAnnotations = true; model.canvasTool = .paint; model.toggleFeaturePick()
            XCTAssertEqual(model.canvasTool, .paint)
            model.canvasTool = .pan; model.toggleFeaturePick(); model.busy = true
            XCTAssertEqual(model.canvasTool, .pan)
            XCTAssertFalse(model.dirty)
            model.busy = false; model.document?.annotations[0].hidden = true; model.toggleFeaturePick()
            XCTAssertEqual(model.canvasTool, .pan)
        }
    }
}
