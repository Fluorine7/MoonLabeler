// SPDX-License-Identifier: GPL-3.0-or-later
import XCTest
@testable import MoonCore

final class ReleaseParityTests: XCTestCase {
    func testReleaseMatchesPythonProjectAndRuntime() throws {
        let repo = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
            .deletingLastPathComponent().deletingLastPathComponent()
        XCTAssertFalse(Catalog.version.isEmpty)
        for (path, key) in [("pyproject.toml", "version"), ("moonlabeler/__init__.py", "__version__")] {
            let source = try String(contentsOf: repo.appendingPathComponent(path), encoding: .utf8)
            let version = source.split(separator: "\n").first { $0.hasPrefix(key + " = ") }
            XCTAssertEqual(version.map(String.init), "\(key) = \"\(Catalog.version)\"", "Check feature parity before updating Swift's VERSION.txt")
        }
    }

    func testEveryBundledFeatureAndLandingHasOfflineDetails() throws {
        let catalog = try Catalog.bundled()
        XCTAssertGreaterThan(catalog.count, 9000)
        let missing = catalog.compactMap { feature -> String? in
            let details = FeatureDetails(feature, catalog: [])
            guard details.origin?.isEmpty == false, details.approvalYear != nil,
                  details.source?.absoluteString == "https://planetarynames.wr.usgs.gov/Feature/" + feature.id else { return feature.id }
            return nil
        }
        XCTAssertTrue(missing.isEmpty, "Missing facts for \(missing.count) entries: \(missing.prefix(3))")
        var hommel = try XCTUnwrap(catalog.first { $0.id == "10033" })
        let entry = FeatureDetails(hommel, catalog: catalog)
        XCTAssertEqual(entry.parentCrater?.name, "Hommel")
        XCTAssertEqual(entry.approvalYear, 2006)
        XCTAssertTrue(entry.origin?.hasPrefix("Johann;") == true)
        hommel.origin = "New information"; hommel.approvalYear = 2026
        let cached = try JSONDecoder().decode(Feature.self, from: JSONEncoder().encode(hommel))
        let updated = FeatureDetails(cached, catalog: catalog)
        XCTAssertEqual(updated.origin, hommel.origin)
        XCTAssertEqual(updated.approvalYear, 2026)
        let sites = try AnnotationSceneBuilder.landings()
        XCTAssertEqual(sites.first { $0.name == "Apollo 11" }?.landingDateUTC, "1969-07-20")
        for site in sites {
            let details = FeatureDetails(site, catalog: catalog)
            XCTAssertNotNil(site.landingDateUTC); XCTAssertNil(details.approvalYear)
            XCTAssertEqual(details.source?.host, "nssdc.gsfc.nasa.gov")
        }
    }

    func testUSGSImportReadsNamesAndNativeDBFDates() throws {
        let fields = [("approval", "Adopted by IAU"), ("name", "Hommel C"), ("center_lat", "-54.91"),
                      ("center_lon", "29.82"), ("link", "https://planetarynames.wr.usgs.gov/Feature/10033"),
                      ("type", "Satellite Feature"), ("origin", "Updated origin"), ("approvaldt", "20260123")]
        let length = 33 + fields.count * 32, record = fields.reduce(1) { $0 + $1.1.utf8.count }
        var bytes = [UInt8](repeating: 0, count: length + record)
        bytes[4] = 1; bytes[8] = UInt8(length % 256); bytes[9] = UInt8(length / 256); bytes[10] = UInt8(record)
        bytes[length-1] = 0x0d; bytes[length] = 0x20
        var offset = length + 1
        for (index, pair) in fields.enumerated() {
            let base = 32 * (index + 1)
            bytes.replaceSubrange(base..<(base + pair.0.utf8.count), with: pair.0.utf8)
            bytes[base+16] = UInt8(pair.1.utf8.count)
            bytes.replaceSubrange(offset..<(offset + pair.1.utf8.count), with: pair.1.utf8)
            offset += pair.1.utf8.count
        }
        let features = try CatalogueUpdate.parseDBF(bytes, previous: [], task: ComputeTask())
        let item = FeatureDetails(try XCTUnwrap(features.first), catalog: features)
        XCTAssertEqual(item.origin, "Updated origin")
        XCTAssertEqual(item.approvalYear, 2026)
        XCTAssertEqual(CatalogueUpdate.approvalYear("2025-05-04"), 2025)
        XCTAssertNil(CatalogueUpdate.approvalYear("00000000"))
    }

    func testRegenerationOnlyRebuildsChangedLayers() throws {
        let dem = try ElevationMap(url: XCTUnwrap(DataStore.bundledDEM))
        var document = MoonDocument(imagePath: "map.jpg")
        document.imageWidth = 160; document.imageHeight = 120
        document.calibration = Calibration(geometry: MoonGeometry(native: [1,0,0, 0,1,0, 0,0,1, 0,1,0, 384400], utc: "2026-07-08T15:00:00Z"), matrix: [[145,0,80],[0,-145,60]])
        document.changeStyle {
            $0.set("grid_spacing", 10.0); $0.set("elevation_enabled", true); $0.set("contour_enabled", true)
            $0.set("terminator_enabled", true); $0.set("terminator_source", "time")
        }
        let photo = PhotoPixels(width: 160, height: 120, rgba: [UInt8](repeating: 180, count: 160 * 120 * 4))
        let source = UUID()
        func build(_ previous: MapLayers? = nil, _ revision: UUID = source) throws -> MapLayers {
            try MapBuilder.build(document: document, photo: photo, dem: previous == nil ? dem : nil,
                                 task: ComputeTask(), reusing: previous, sourceRevision: revision)
        }
        let initial = try build()
        XCTAssertFalse(initial.grid.isEmpty); XCTAssertFalse(initial.terminator.isEmpty); XCTAssertFalse(initial.contours.isEmpty)
        for line in initial.grid + initial.terminator {
            XCTAssertTrue(line.points.allSatisfy { (-0.00001...160.00001).contains($0.x) && (-0.00001...120.00001).contains($0.y) })
        }
        document.changeStyle {
            $0.set("grid_opacity", 0.3); $0.set("elevation_opacity", 0.4); $0.set("contour_opacity", 0.7)
            $0.set("label_opacity", 0.6); $0.set("map_light_threshold", 42.0)
        }
        let live = try build(initial)
        XCTAssertTrue(live.lightness === initial.lightness)
        XCTAssertTrue(sameStorage(live.grid, initial.grid))
        XCTAssertTrue(sameStorage(live.terminator, initial.terminator))
        XCTAssertTrue(sameStorage(live.contours, initial.contours))
        XCTAssertTrue(sameStorage(try XCTUnwrap(live.elevation).rgba, try XCTUnwrap(initial.elevation).rgba))
        document.changeStyle { $0.set("grid_spacing", 20.0); $0.set("elevation_palette", "antique") }
        let styled = try build(live)
        XCTAssertFalse(sameStorage(live.grid, styled.grid))
        XCTAssertNotEqual(styled.elevation?.rgba, live.elevation?.rgba)
        XCTAssertTrue(sameStorage(styled.contours, live.contours))
        XCTAssertThrowsError(try build(styled, UUID()), "A different photo or DEM cannot reuse old heights")
        document.calibration?.matrix[0][2] += 3
        XCTAssertThrowsError(try build(styled), "A changed registration must sample the DEM again")
    }
    private func sameStorage<T>(_ a: [T], _ b: [T]) -> Bool {
        a.withUnsafeBufferPointer { first in b.withUnsafeBufferPointer { first.baseAddress == $0.baseAddress } }
    }
    func testGridCrossingsAndContourSaddles() throws {
        let frame = CGSize(width: 10, height: 20)
        let crossing = try XCTUnwrap(MapBuilder.clip(PixelPoint(-10, 5), PixelPoint(20, 5), to: frame))
        XCTAssertEqual(crossing.0, PixelPoint(0, 5)); XCTAssertEqual(crossing.1, PixelPoint(10, 5))
        XCTAssertNil(MapBuilder.clip(PixelPoint(-1, 5), PixelPoint(-1, 25), to: frame))
        let saddle = HeightRaster(width: 2, height: 2, photoWidth: 2, photoHeight: 2, values: [4,-1,-2,1], resolutionKM: 1)
        let lines = saddle.contours(interval: 10)
        XCTAssertEqual(lines.count, 2)
        XCTAssertTrue(lines.contains { $0.points.contains(where: { $0.y == 0.5 }) && $0.points.contains(where: { $0.x == 1.5 }) })
        var missing = saddle; missing.values[0] = .nan
        XCTAssertTrue(missing.contours(interval: 10).isEmpty)
    }
}
