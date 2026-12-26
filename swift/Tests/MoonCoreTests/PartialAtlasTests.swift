// SPDX-License-Identifier: GPL-3.0-or-later
import XCTest
import simd
@testable import MoonCore

final class PartialAtlasTests: XCTestCase {
    private let utc = "2026-12-22T15:00:00Z"

    func testLargeMarePhotoRegistersWithoutAnObservedLimb() throws {
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
            .deletingLastPathComponent().deletingLastPathComponent()
        let file = root.appendingPathComponent("20261222.jpg")
        guard FileManager.default.fileExists(atPath: file.path) else { throw XCTSkip("Local photographer image required") }
        let photo = try PhotoPixels.load(file), features = try Catalog.load()
        var state = ProjectState()
        state.utc = utc
        let result = try RecognitionEngine.identify(photo: photo, geometry: NativeCompute.ephemeris(utc: utc),
            state: state, features: features, dem: nil, task: ComputeTask(), progress: { _ in })
        XCTAssertGreaterThan(result.matches, 200)
        XCTAssertGreaterThan(result.coverage, 0.65)
        XCTAssertLessThan(result.rms, 6)
        XCTAssertEqual(result.calibration.geometry.utc, utc)
        XCTAssertNil(result.calibration.distortion)
        let folds = try XCTUnwrap(result.details["validation_folds"]?.array)
        XCTAssertGreaterThanOrEqual(folds.count, 4)
        XCTAssertGreaterThanOrEqual(folds.reduce(0) { $0 + ($1.object["count"]?.number ?? 0) }, 80)
        // Approximate rim centres read from the photograph in its original pixel grid.
        for (name, x, y) in [("Daniell", 368.0, 1024.0), ("Posidonius", 666, 1094),
                             ("Plinius", 2090, 1816), ("Ross", 2400, 2082),
                             ("Godin", 2935, 3542), ("Theophilus", 5000, 2635)] {
            let point = result.calibration.project(try XCTUnwrap(features.first { $0.name == name })).point
            XCTAssertLessThan(hypot(point.x - x, point.y - y), 16, name)
        }
    }

    func testPartialAtlasNeedsFreshMatchesAtTheCorrectedView() throws {
        let geometry = try NativeCompute.ephemeris(utc: utc), task = ComputeTask()
        func shifted(_ degrees: Double) -> MoonGeometry {
            var view = geometry
            let angle = degrees * Double.pi / 180
            let observer = cos(angle) * geometry.observerVector + sin(angle) * geometry.rightVector
            let right = simd_cross(geometry.northVector, observer)
            view.observer = [observer.x, observer.y, observer.z]
            view.right = [right.x, right.y, right.z]
            return view
        }
        let actual = shifted(-2.4)
        let atlas = try ReferenceRenderer.atlas(geometry: actual, size: 4000, task: task)
        let crop = CGRect(x: 2010, y: 1150, width: 1800, height: 1350)
        let photo = try atlas.image.cropped(crop)
        var state = ProjectState()
        state.utc = utc
        let result = try RecognitionEngine.identify(photo: photo, geometry: geometry, state: state,
            features: [], dem: nil, task: task, progress: { _ in })
        XCTAssertGreaterThan(try XCTUnwrap(result.details["detail_correlation"]?.number), 0.35)
        XCTAssertEqual(try XCTUnwrap(result.details["view_offset_deg"]?.array.first?.number), -2.4, accuracy: 0.25)
        let expected = Calibration(geometry: actual, matrix: atlas.matrix)
        for x in [150.0, 900, 1650] {
            for y in [150.0, 675, 1200] {
                let surface = actual.unproject(expected.modelPoint(PixelPoint(x + crop.minX, y + crop.minY)))
                let point = result.calibration.photoPoint(result.calibration.geometry.project(
                    latitude: surface.latitude, longitude: surface.longitude).point)
                XCTAssertLessThan(hypot(point.x - x, point.y - y), 4)
            }
        }
        var mirrored = photo
        for y in 0..<photo.height {
            for x in 0..<(photo.width / 2) {
                let left = (y * photo.width + x) * 4, right = (y * photo.width + photo.width - 1 - x) * 4
                for c in 0..<4 { mirrored.rgba.swapAt(left + c, right + c) }
            }
        }
        let mirror = try RecognitionEngine.identify(photo: mirrored, geometry: geometry, state: state,
            features: [], dem: nil, task: task, progress: { _ in })
        let matrix = mirror.calibration.matrix
        XCTAssertLessThan(matrix[0][0] * matrix[1][1] - matrix[1][0] * matrix[0][1], 0)
        XCTAssertGreaterThan(mirror.matches, 200)
        XCTAssertEqual(try XCTUnwrap(mirror.details["view_offset_deg"]?.array.first?.number), -2.4, accuracy: 0.25)
        XCTAssertEqual(mirror.calibration.geometry.utc, utc)
        // A similar-looking atlas 4.8 degrees away must not pass as a small view correction.
        XCTAssertThrowsError(try RecognitionEngine.identify(photo: photo, geometry: shifted(2.4), state: state,
            features: [], dem: nil, task: task, progress: { _ in })) { error in
            XCTAssertTrue(error.localizedDescription.contains("自动配准尚未通过独立验证"))
        }
    }

    func testAtlasFootprintUsesAveragedLuminanceAndExcludesMaskedPixels() {
        var photo = PhotoPixels(width: 600, height: 600, rgba: [UInt8](repeating: 0, count: 600 * 600 * 4))
        let matrix = [[100.0, 0, 300], [0, 100.0, 300]]
        for i in 0..<(600 * 600) { photo.rgba[i*4+2] = 180 }
        XCTAssertTrue(RecognitionEngine.atlasContainsForeground(photo: photo, matrix: matrix, mask: nil))
        for i in 0..<(600 * 50) { photo.rgba[i*4+1] = 200 }
        XCTAssertFalse(RecognitionEngine.atlasContainsForeground(photo: photo, matrix: matrix, mask: nil))
        var mask = [UInt8](repeating: 255, count: 600 * 600)
        for i in 0..<(600 * 60) { mask[i] = 0 }
        XCTAssertTrue(RecognitionEngine.atlasContainsForeground(photo: photo, matrix: matrix, mask: mask))
    }
}
