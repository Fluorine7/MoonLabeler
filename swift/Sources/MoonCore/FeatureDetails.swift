// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

/// Catalogue data stays independent of edited captions and project files.
public struct FeatureDetails: Sendable {
    public let feature: Feature
    public let parentCrater: Feature?
    public let origin: String?
    public let approvalYear: Int?
    public let source: URL?

    private struct Snapshot: Decodable {
        struct Entry: Decodable {
            let origin: String
            let approvalYear: Int?
        }
        let features: [String: Entry]
    }
    private static let entries: [String: Snapshot.Entry] = {
        guard let url = Catalog.resource("feature_details", "json") else { return [:] }
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        return (try? decoder.decode(Snapshot.self, from: Data(contentsOf: url)))?.features ?? [:]
    }()

    public init(_ feature: Feature, catalog: [Feature]) {
        self.feature = feature
        if feature.kind == "Satellite Feature", let separator = feature.name.lastIndex(of: " "),
           feature.name[feature.name.index(after: separator)...].count == 1,
           let letter = feature.name.last, letter.isASCII, letter.isUppercase {
            let name = feature.name[..<separator]
            parentCrater = catalog.first { $0.kind == "Crater, craters" && $0.name == name }
        } else {
            parentCrater = nil
        }
        if feature.kind == "Landing Site" {
            origin = nil
            approvalYear = nil
            source = feature.landingSource
        } else {
            // A refreshed DBF entry supersedes the snapshot, even for an empty origin.
            let snapshot = feature.origin == nil ? Self.entries[feature.id] : nil
            origin = feature.origin ?? snapshot?.origin
            approvalYear = feature.origin == nil ? snapshot?.approvalYear : feature.approvalYear
            source = !feature.id.isEmpty && feature.id.utf8.allSatisfy { (48...57).contains($0) }
                ? URL(string: "https://planetarynames.wr.usgs.gov/Feature/" + feature.id) : nil
        }
    }
}
