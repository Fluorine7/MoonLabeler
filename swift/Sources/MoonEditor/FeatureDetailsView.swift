// SPDX-License-Identifier: GPL-3.0-or-later
import AppKit
import SwiftUI
import MoonCore

enum FeatureTypeNames {
    static func label(_ kind: String) -> String {
        let key = kind.components(separatedBy: ",")[0]
        return ["Albedo Feature": "反照率特征", "Astronaut-named features": "宇航员命名地形",
                "Catena": "坑链", "Crater": "环形山", "Dorsum": "月脊", "Lacus": "月湖",
                "Landing Site": "着陆点", "Mare": "月海", "Mons": "山与山脉", "Oceanus": "月洋",
                "Palus": "月沼", "Planitia": "平原", "Promontorium": "月岬", "Rima": "月溪",
                "Rupes": "月崖", "Satellite Feature": "附属地形", "Sinus": "月湾",
                "Statio": "着陆基地", "Vallis": "月谷"][key] ?? kind
    }
}

struct FeaturePresentation {
    let details: FeatureDetails
    let language: String
    func tr(_ text: String) -> String { InterfaceText.translate(text, language: language) }
    var caption: String {
        details.feature.caption(language == "English" ? .english : language == "繁體中文" ? .traditional : .chinese)
    }
    var facts: [(String, String)] {
        let feature = details.feature
        var rows = [(tr("地形类别"), tr(FeatureTypeNames.label(feature.kind)))]
        if let parent = details.parentCrater {
            rows.append((tr("所属主坑"), parent.caption(language == "English" ? .english : language == "繁體中文" ? .bilingualTraditional : .bilingual)))
        }
        if feature.diameter > 0 { rows.append((tr("目录直径"), String(format: "%.2f km", feature.diameter))) }
        let lat = String(format: "%.2f° ", abs(feature.latitude)) + (feature.latitude < 0 ? "S" : "N")
        let lon = String(format: "%.2f° ", abs(feature.longitude)) + (feature.longitude < 0 ? "W" : "E")
        rows.append((tr("中心坐标"), lat + "   " + lon))
        if let date = feature.landingDateUTC { rows.append((tr("着陆日期（UTC）"), date)) }
        if let year = details.approvalYear { rows.append((tr("IAU 批准年份"), String(year))) }
        return rows
    }
}

private struct FeatureDetailsView: View {
    let info: FeaturePresentation
    let close: () -> Void
    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            VStack(alignment: .leading, spacing: 4) {
                Text(verbatim: info.caption).font(.system(size: 20, weight: .semibold))
                if info.caption != info.details.feature.name {
                    Text(verbatim: info.details.feature.name).foregroundStyle(EditorPalette.secondary)
                }
            }
            Divider()
            Grid(alignment: .leading, horizontalSpacing: 22, verticalSpacing: 8) {
                ForEach(info.facts, id: \.0) { key, value in
                    GridRow {
                        Text(verbatim: key).foregroundStyle(EditorPalette.secondary)
                        Text(verbatim: value).monospacedDigit()
                    }
                }
            }
            if let origin = info.details.origin, !origin.isEmpty {
                Divider()
                VStack(alignment: .leading, spacing: 6) {
                    Text(info.tr("命名由来")).fontWeight(.semibold)
                    Text(verbatim: origin).fixedSize(horizontal: false, vertical: true)
                    Text(info.tr("IAU / USGS 地名录原文")).font(.caption).foregroundStyle(EditorPalette.secondary)
                }
            }
            HStack {
                if let source = info.details.source {
                    Button(info.tr(info.details.feature.kind == "Landing Site" ? "查看 NASA 来源" : "查看 USGS 条目")) {
                        NSWorkspace.shared.open(source)
                    }
                }
                Spacer()
                Button(info.language == "English" ? "Close" : info.tr("关闭"), action: close)
                    .keyboardShortcut(.cancelAction)
            }.buttonStyle(EditorButtonStyle())
        }
        .textSelection(.enabled).font(.system(size: 14)).padding(20).frame(width: 470)
        .background(EditorPalette.panel).foregroundStyle(EditorPalette.text).preferredColorScheme(.dark)
    }
}

@MainActor
final class FeatureDetailsController: NSWindowController, NSWindowDelegate {
    weak var model: EditorModel?
    let info: FeaturePresentation
    init(model: EditorModel, details: FeatureDetails) {
        self.model = model
        info = FeaturePresentation(details: details, language: model.uiLanguage)
        let window = NSWindow(contentRect: .zero, styleMask: [.titled, .closable], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.identifier = NSUserInterfaceItemIdentifier("moon-feature-details")
        window.title = model.tr("地形介绍")
        window.appearance = NSAppearance(named: .darkAqua)
        let view = NSHostingView(rootView: FeatureDetailsView(info: info) { [weak window] in window?.close() })
        window.contentView = view
        window.setContentSize(view.fittingSize)
        super.init(window: window)
        window.delegate = self
        window.center()
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }
    func windowWillClose(_ notification: Notification) {
        if model?.featureDetailsWindow === self { model?.featureDetailsWindow = nil }
    }
}

@MainActor
extension EditorModel {
    private static let landingSites = (try? AnnotationSceneBuilder.landings()) ?? []
    private static let pickPrompt = "请点选照片上的地名标注，按 Esc 退出。"
    func featureForLabel(_ annotation: Annotation?) -> Feature? {
        guard let id = annotation?.featureID else { return nil }
        return features.first { $0.id == id } ?? Self.landingSites.first { $0.id == id }
    }
    func toggleFeaturePick() {
        if canvasTool == .featureDetails { cancelFeaturePick(); return }
        guard !busy, canvasTool == .pan, placementText == nil else { return }
        guard showAnnotations, let document = displayDocument, document.style.number("label_opacity", 1) > 0,
              document.annotations.contains(where: {
                  AnnotationSceneBuilder.visible($0, document: document, scene: scene) && featureForLabel($0) != nil
              }) else {
            status = "请先生成并显示地名标注。"
            return
        }
        canvasTool = .featureDetails
        status = Self.pickPrompt
    }
    func cancelFeaturePick() {
        guard canvasTool == .featureDetails else { return }
        canvasTool = .pan
        if status == Self.pickPrompt { status = "" }
    }
    func showFeatureDetails(_ annotation: Annotation?) {
        guard !busy, let feature = featureForLabel(annotation) else { return }
        cancelFeaturePick()
        let oldFrame = featureDetailsWindow?.window?.frame
        featureDetailsWindow?.close()
        let controller = FeatureDetailsController(model: self, details: FeatureDetails(feature, catalog: features))
        featureDetailsWindow = controller
        if let oldFrame { controller.window?.setFrameTopLeftPoint(NSPoint(x: oldFrame.minX, y: oldFrame.maxY)) }
        controller.showWindow(nil)
    }
}
