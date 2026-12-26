// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import CoreGraphics
import CMoonNative
import simd

public struct MapLine: Codable, Sendable {
    public var points: [PixelPoint]
    public var major: Bool
    public var value: Double
    public var text: String?
    public var captionPosition: PixelPoint?
    public init(_ points: [PixelPoint], major: Bool = false, value: Double = 0, text: String? = nil) {
        self.points = points; self.major = major; self.value = value; self.text = text
    }
}

private func pathLength(_ points: [PixelPoint]) -> Double {
    zip(points, points.dropFirst()).reduce(0) { $0 + hypot($1.1.x - $1.0.x, $1.1.y - $1.0.y) }
}

public struct HeightRaster: Sendable {
    public var width: Int, height: Int
    public var photoWidth: Int, photoHeight: Int
    public var values: [Float]
    public var resolutionKM: Double
    public func contours(interval: Double, art: String = "standard") -> [MapLine] {
        let finite = values.filter(\.isFinite)
        guard let minimum = finite.min(), let maximum = finite.max(), minimum < maximum, interval > 0 else { return [] }
        var output: [MapLine] = []
        let start = Int(ceil(Double(minimum) / interval)), end = Int(floor(Double(maximum) / interval))
        guard start <= end, end - start < 1000 else { return [] }
        let minimumLength = art == "topographic" || art == "redalert" ? Double(min(photoWidth, photoHeight)) * 0.009 : 0
        let scaleX = Double(photoWidth) / Double(width), scaleY = Double(photoHeight) / Double(height)
        // Top, right, bottom, left. Shared edges always use the same direction.
        let geometry = [(0, 1, 0.0, 0.0, 1.0, 0.0), (1, 2, 1.0, 0.0, 0.0, 1.0),
                        (3, 2, 0.0, 1.0, 1.0, 0.0), (0, 3, 0.0, 0.0, 0.0, 1.0)]
        let cases = [[], [3, 0], [0, 1], [3, 1], [1, 2], [0, 1, 2, 3], [0, 2], [3, 2],
                     [2, 3], [0, 2], [0, 3, 1, 2], [1, 2], [1, 3], [0, 1], [0, 3], []]
        for index in start...end {
            let level = Double(index) * interval
            var neighbours: [Int: [Int]] = [:], positions: [Int: PixelPoint] = [:]
            var ordered: [Int] = []
            for y in 0..<(height - 1) { for x in 0..<(width - 1) {
                let i = y * width + x
                let a = Double(values[i]), b = Double(values[i+1]), c = Double(values[i+width+1]), d = Double(values[i+width])
                guard a.isFinite, b.isFinite, c.isFinite, d.isFinite else { continue }
                var code = (a >= level ? 1 : 0) | (b >= level ? 2 : 0) | (c >= level ? 4 : 0) | (d >= level ? 8 : 0)
                guard code != 0, code != 15 else { continue }
                if code == 5 || code == 10 {
                    code = (a-level)*(c-level) >= (b-level)*(d-level) ? 5 : 10
                }
                let corners = [a, b, c, d], keys = [i*2, (i+1)*2+1, (i+width)*2, i*2+1]
                let edges = cases[code]
                for edge in edges where positions[keys[edge]] == nil {
                    let (from, to, x0, y0, dx, dy) = geometry[edge]
                    let f = (level - corners[from]) / (corners[to] - corners[from])
                    positions[keys[edge]] = PixelPoint((Double(x) + 0.5 + x0 + dx*f) * scaleX,
                                                      (Double(y) + 0.5 + y0 + dy*f) * scaleY)
                    ordered.append(keys[edge])
                }
                for pair in stride(from: 0, to: edges.count, by: 2) {
                    let first = keys[edges[pair]], second = keys[edges[pair + 1]]
                    neighbours[first, default: []].append(second); neighbours[second, default: []].append(first)
                }
            } }
            let starts = ordered.filter { neighbours[$0]?.count == 1 } + ordered
            for start in starts {
                guard !(neighbours[start] ?? []).isEmpty else { continue }
                var keys = [start], current = start
                while let following = neighbours[current]?.popLast() {
                    neighbours[following]?.removeAll { $0 == current }
                    keys.append(following); current = following
                }
                var points = keys.compactMap { positions[$0] }
                if points.count > 2 {
                    let original = points
                    points = [original[0]]
                    for i in 1..<(original.count - 1) {
                        let a = original[i - 1], b = original[i], c = original[i + 1]
                        if abs((b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x)) > 1e-8 { points.append(b) }
                    }
                    points.append(original.last!)
                }
                let length = pathLength(points)
                if length > 1e-6, length >= minimumLength { output.append(MapLine(points, major: index % 5 == 0, value: level)) }
            }
        }
        return output
    }
    public var automaticInterval: Double {
        var gradients: [Double] = []
        for y in 0..<(height - 1) { for x in 0..<(width - 1) {
            let a = values[y * width + x], b = values[y * width + x + 1], c = values[(y + 1) * width + x + 1], d = values[(y + 1) * width + x]
            if [a, b, c, d].allSatisfy(\.isFinite) { gradients.append(Double(hypot((b - a + c - d) * 0.5, (d - a + c - b) * 0.5))) }
        } }
        gradients.sort()
        guard !gradients.isEmpty else { return 0.5 }
        let rank = Double(gradients.count - 1) * 0.8, fraction = rank - floor(rank)
        let gradient = gradients[Int(rank)] * (1 - fraction) + gradients[Int(ceil(rank))] * fraction
        let target = gradient * Double(min(width, height)) / 1000 * 8
        return [0.25, 0.5, 1.0, 2.0].first { $0 >= target } ?? 2
    }
}

public final class PhotoLightness: @unchecked Sendable {
    public let width: Int, height: Int
    public let photoWidth: Int, photoHeight: Int
    public let values: [UInt8]
    public let automaticThreshold: Int
    public init(photo: PhotoPixels, calibration: Calibration?) throws {
        let small = try photo.resized(maximum: 512)
        width = small.width; height = small.height; photoWidth = photo.width; photoHeight = photo.height
        var automatic: Int32 = 1, error = nativeError()
        guard let pointer = mn_lightness(small.rgba, Int32(width), Int32(height), 4, &automatic, &error) else { throw failure(error) }
        defer { mn_free(pointer) }
        values = Array(UnsafeBufferPointer(start: pointer, count: width * height))
        var samples: [UInt8] = []
        for y in 0..<height { for x in 0..<width {
            if let calibration {
                let point = PixelPoint((Double(x) + 0.5) * Double(photo.width) / Double(width), (Double(y) + 0.5) * Double(photo.height) / Double(height))
                if !calibration.geometry.unproject(calibration.modelPoint(point)).visible { continue }
            }
            samples.append(values[y * width + x])
        } }
        if samples.isEmpty { automaticThreshold = 1 }
        else {
            let high = samples.sorted()[Int(Double(samples.count - 1) * 0.95)]
            var histogram = [Double](repeating: 0, count: 256)
            for value in samples { histogram[Int(value)] += 1 }
            let total = Double(samples.count), sum = histogram.enumerated().reduce(0) { $0 + Double($1.offset) * $1.element }
            var weight = 0.0, mean = 0.0, variance = -1.0, otsu = 0
            for level in 0..<256 {
                weight += histogram[level]; mean += Double(level) * histogram[level]
                guard weight > 0, weight < total else { continue }
                let a = mean / weight, b = (sum - mean) / (total - weight), score = weight * (total - weight) * (a - b) * (a - b)
                if score > variance { variance = score; otsu = level }
            }
            var threshold = max(1, Int(min(Double(otsu) * 0.35, Double(high) * 0.15).rounded()))
            if calibration?.distortion != nil { threshold = max(threshold, 30, Int((Double(high) * 0.25).rounded())) }
            automaticThreshold = threshold
        }
    }
    public func coverage(threshold: Int?) throws -> PhotoPixels {
        var error = nativeError()
        guard let pointer = mn_coverage(values, Int32(width), Int32(height), Int32(threshold ?? automaticThreshold), &error) else { throw failure(error) }
        defer { mn_free(pointer) }
        var rgba = [UInt8](repeating: 255, count: width * height * 4)
        for index in 0..<(width * height) { for channel in 0..<4 { rgba[index * 4 + channel] = pointer[index] } }
        return PhotoPixels(width: width, height: height, rgba: rgba)
    }
    public func score(feature: Feature, anchor: PixelPoint, calibration: Calibration) -> Int {
        let radius = max(4, min(Double(min(photoWidth, photoHeight)) * 0.08, feature.diameter * calibration.scale / (2 * moonRadius) * 1.12))
        var samples: [UInt8] = []
        for iy in -6...6 { for ix in -6...6 where ix * ix + iy * iy <= 36 {
            let x = min(width - 1, max(0, Int((anchor.x + Double(ix) / 6 * radius) / Double(photoWidth) * Double(width))))
            let y = min(height - 1, max(0, Int((anchor.y + Double(iy) / 6 * radius) / Double(photoHeight) * Double(height))))
            samples.append(values[y * width + x])
        } }
        if feature.kind == "Crater, craters" || feature.kind == "Satellite Feature" {
            for ring in [0.85, 1.0, 1.15] { for point in FeatureGeometry.ring(feature, factor: ring) {
                let projected = calibration.geometry.project(latitude: point.latitude, longitude: point.longitude)
                guard projected.visible else { continue }
                let pixel = calibration.photoPoint(projected.point)
                let x = Int(pixel.x / Double(photoWidth) * Double(width)), y = Int(pixel.y / Double(photoHeight) * Double(height))
                if x >= 0, y >= 0, x < width, y < height { samples.append(values[y * width + x]) }
            } }
        }
        samples.sort(); return samples.isEmpty ? 0 : Int(samples[Int(Double(samples.count - 1) * 0.8)])
    }
}

public struct MapLayers: Sendable {
    fileprivate struct Sampling: Equatable, Sendable {
        let source: UUID
        let width, height: Int
        let camera: Calibration
        let surface, terrainPath: String
    }
    fileprivate var sampling: Sampling?
    fileprivate var style: ProjectStyle?
    public var grid: [MapLine] = []
    public var contours: [MapLine] = []
    public var terminator: [MapLine] = []
    public var raster: HeightRaster?
    public var elevation: PhotoPixels?
    public var contourInterval: Double?
    public var terminatorUnreliable = false
    public var lightness: PhotoLightness?
    public init() {}
}

public enum MapBuilder {
    public static let palettes: [String: [String]] = [
        "terrain": ["#20385b", "#337d9e", "#7aafad", "#cbc89a", "#d9a365", "#b86548", "#f3dfce"],
        "antique": ["#142635", "#29475f", "#4e7892", "#c5b78a", "#d9b56e", "#e4c184", "#eddaad"],
        "wilderness": ["#302c19", "#494222", "#72642e", "#a28f46", "#c3ab68", "#d5c28b", "#e6d5a7"],
        "cyanotype": ["#071b37", "#0b3669", "#1f5f98", "#ece2bd", "#f1d6a0", "#f3dda9", "#fff3d3"],
        "copperplate": ["#062f39", "#0e4d55", "#236776", "#e8a064", "#cf7845", "#edac69", "#f7e4b9"],
        "inkwash": ["#18252a", "#2f494d", "#48676b", "#d5d2b8", "#c8a393", "#eee0c6", "#f5f0dc"],
        "redalert": ["#183c47", "#294e35", "#568432", "#c7ae62", "#a48b5c", "#bdb197", "#e6dcc5"],
        "relief_atlas": ["#142b60", "#265b9c", "#63bec7", "#c4dda9", "#e7d195", "#b78149", "#853e2a"],
    ]
    public static func build(document: MoonDocument, photo: PhotoPixels, dem: ElevationMap?, task: ComputeTask,
                             reusing: MapLayers? = nil, sourceRevision: UUID? = nil) throws -> MapLayers {
        var layers = MapLayers()
        let style = document.style
        guard let calibration = document.calibration else { return layers }
        try task.check()
        // The editor changes this token on every photo load and DEM replacement,
        // including a re-import under the same name. Never infer identity from paths.
        layers.sampling = sourceRevision.map {
            MapLayers.Sampling(source: $0, width: document.imageWidth, height: document.imageHeight, camera: calibration,
                               surface: document.state.projectionSurface, terrainPath: document.state.terrainPath)
        }
        layers.style = style
        let cached = layers.sampling != nil && layers.sampling == reusing?.sampling ? reusing : nil
        layers.lightness = try cached?.lightness ?? PhotoLightness(photo: photo, calibration: calibration)
        let spacing = Int(style.number("grid_spacing", 0))
        let frame = CGSize(width: document.imageWidth, height: document.imageHeight)
        if let cached, cached.style?.number("grid_spacing", 0) == Double(spacing) {
            layers.grid = cached.grid
        } else if spacing > 0 {
            layers.grid = try gridLines(frame: frame, calibration: calibration, spacing: spacing, task: task)
        }
        if style.elevationEnabled || style.contourEnabled {
            let raster = try cached?.raster ?? sampleHeights(document, calibration: calibration, dem: dem, task: task)
            layers.raster = raster
            if style.elevationEnabled {
                let palette = style.string("elevation_palette", "terrain")
                if let cached, let old = cached.style, old.art == style.art, old.string("elevation_palette", "terrain") == palette,
                   old.contourInterval == style.contourInterval { layers.elevation = cached.elevation }
                if layers.elevation == nil { layers.elevation = colorize(raster, palette: palette, photo: photo, style: style) }
            }
            if style.contourEnabled {
                if let cached, cached.style?.art == style.art, cached.style?.contourInterval == style.contourInterval, let interval = cached.contourInterval {
                    layers.contourInterval = interval
                    layers.contours = cached.contours
                } else {
                    let interval = style.contourInterval ?? raster.automaticInterval
                    layers.contourInterval = interval
                    layers.contours = raster.contours(interval: interval, art: style.art)
                }
            }
        }
        if style.bool("terminator_enabled") {
            let source = style.string("terminator_source", "photo")
            if let cached, cached.style?.bool("terminator_enabled") == true, cached.style?.string("terminator_source", "photo") == source {
                layers.terminator = cached.terminator
                layers.terminatorUnreliable = cached.terminatorUnreliable
            } else if source == "photo" {
                let sample = try photo.resized(maximum: 480), gray = sample.gray
                var valid = [UInt8](repeating: 0, count: sample.width * sample.height), vectors = [Double](repeating: 0, count: sample.width * sample.height * 3)
                for y in 0..<sample.height { for x in 0..<sample.width {
                    let p = PixelPoint((Double(x) + 0.5) * Double(document.imageWidth) / Double(sample.width), (Double(y) + 0.5) * Double(document.imageHeight) / Double(sample.height))
                    let position = calibration.geometry.unproject(calibration.modelPoint(p)), index = y * sample.width + x
                    guard position.visible else { continue }
                    let vector = surfaceVector(latitude: position.latitude, longitude: position.longitude)
                    if simd_dot(vector, calibration.geometry.observerVector) > 0.12 { valid[index] = 255; vectors[index * 3] = vector.x; vectors[index * 3 + 1] = vector.y; vectors[index * 3 + 2] = vector.z }
                } }
                var normal = [Double](repeating: 0, count: 3)
                if mn_photo_sun(gray, valid, vectors, Int32(sample.width), Int32(sample.height), &normal) != 0 {
                    layers.terminator = terminator(sun: SIMD3(normal[0], normal[1], normal[2]), calibration: calibration, frame: frame)
                    let samples = layers.terminator.flatMap(\.points).compactMap { p -> Int? in
                        let x = Int(p.x / Double(document.imageWidth) * Double(sample.width)), y = Int(p.y / Double(document.imageHeight) * Double(sample.height))
                        return x >= 0 && y >= 0 && x < sample.width && y < sample.height ? Int(gray[y * sample.width + x]) : nil
                    }.sorted()
                    let domain = gray.enumerated().filter { valid[$0.offset] != 0 }.map(\.element).sorted()
                    if samples.isEmpty || domain.isEmpty || samples[samples.count / 2] > Int(domain[domain.count / 50]) + Int(Double(Int(domain[Int(Double(domain.count - 1) * 0.9)]) - Int(domain[domain.count / 50])) * 0.25) { layers.terminator = [] }
                }
                layers.terminatorUnreliable = layers.terminator.isEmpty
            } else {
                layers.terminator = terminator(sun: calibration.geometry.sunVector, calibration: calibration, frame: frame)
            }
        }
        return layers
    }
    private static func sampleHeights(_ document: MoonDocument, calibration: Calibration, dem: ElevationMap?, task: ComputeTask) throws -> HeightRaster {
        guard let dem else { throw MoonError.invalid("高程着色和等高线需要 LOLA DEM。请先下载或导入高程数据。") }
        let ratio = min(1, 1000.0 / Double(max(document.imageWidth, document.imageHeight)))
        let width = max(2, Int((Double(document.imageWidth) * ratio).rounded(.toNearestOrEven)))
        let height = max(2, Int((Double(document.imageHeight) * ratio).rounded(.toNearestOrEven)))
        var heights = [Float](repeating: .nan, count: width * height)
        let terrain = document.state.projectionSurface == "terrain" ? dem : nil
        for y in 0..<height {
            if y % 16 == 0 { try task.check() }
            for x in 0..<width {
                let pixel = PixelPoint((Double(x) + 0.5) / Double(width) * Double(document.imageWidth), (Double(y) + 0.5) / Double(height) * Double(document.imageHeight))
                let position = calibration.geometry.unproject(calibration.modelPoint(pixel), terrain: terrain)
                if position.visible { heights[y * width + x] = Float(dem.sample(position.latitude, position.longitude)) }
            }
        }
        guard heights.contains(where: \.isFinite) else { throw MoonError.invalid("高程数据没有覆盖当前照片中的月面。") }
        return HeightRaster(width: width, height: height, photoWidth: document.imageWidth, photoHeight: document.imageHeight, values: heights, resolutionKM: dem.resolutionKM)
    }
    private static func gridLines(frame: CGSize, calibration: Calibration, spacing: Int, task: ComputeTask) throws -> [MapLine] {
        let step = max(0.05, min(0.5, 180 / .pi / max(calibration.scale, 1)))
        let inset = min(frame.width, frame.height) * 0.012
        let size = max(6, (min(frame.width, frame.height) * 0.009).rounded(.toNearestOrEven))
        var occupied: [CGRect] = [], result: [MapLine] = []
        for meridian in [true, false] {
            let span = meridian ? 180.0 : 360.0, count = Int(ceil(span / step))
            let fractions = meridian ? [0.5, 0.4, 0.6, 0.3, 0.7] : [0.2, 0.8, 0.3, 0.7]
            for degree in stride(from: meridian ? -180 : -90 + spacing, to: meridian ? 180 : 90, by: spacing) {
                try task.check()
                let coordinates = (0...count).map { index -> (Double, Double) in
                    let value = span * Double(index) / Double(count) - span / 2
                    return meridian ? (value, Double(degree)) : (Double(degree), value)
                }
                var lines = projectedLine(coordinates, calibration: calibration, major: degree == 0, value: Double(degree), clipTo: frame)
                let lengths = lines.map { pathLength($0.points) }
                guard let index = lengths.indices.max(by: { lengths[$0] < lengths[$1] }), lengths[index] >= inset * 8 else { continue }
                let suffix = meridian ? (degree < 0 ? "W" : "E") : (degree < 0 ? "S" : "N")
                let text = degree == 0 ? (meridian ? "0° lon" : "0° lat") : "\(abs(degree))°\(suffix)"
                let points = lines[index].points
                for fraction in fractions {
                    let p = points[Int(Double(points.count) * fraction)]
                    let x = max(inset, min(p.x + inset * 0.3, frame.width - inset * 6))
                    let y = min(frame.height - inset, max(inset * 1.5, p.y - inset * 0.3))
                    let box = CGRect(x: x - size * 0.2, y: y - size * 1.2, width: size * (Double(text.count) * 0.7 + 0.4), height: size * 1.6)
                    if occupied.contains(where: { $0.intersects(box) }) { continue }
                    lines[index].text = text; lines[index].captionPosition = PixelPoint(x, y)
                    occupied.append(box)
                    break
                }
                result += lines
            }
        }
        return result
    }
    private static func terminator(sun: SIMD3<Double>, calibration: Calibration, frame: CGSize) -> [MapLine] {
        var basis = SIMD3<Double>.zero
        basis[(0..<3).min { abs(sun[$0]) < abs(sun[$1]) }!] = 1
        let axis = simd_normalize(simd_cross(sun, basis)), other = simd_cross(sun, axis)
        let step = max(0.05, min(0.5, 180 / .pi / max(calibration.scale, 1))), count = Int(ceil(360 / step))
        let points = (0...count).map { i -> (Double, Double) in let t = Double(i) / Double(count) * 2 * .pi; return coordinates(cos(t) * axis + sin(t) * other) }
        return projectedLine(points, calibration: calibration, clipTo: frame)
    }
    public static func projectedLine(_ coordinates: [(Double, Double)], calibration: Calibration, major: Bool = false, value: Double = 0, text: String? = nil, clipTo frame: CGSize? = nil) -> [MapLine] {
        var result: [MapLine] = [], current: [PixelPoint] = []
        var previous: PixelPoint?
        func finish() {
            if current.count > 1 { result.append(MapLine(current, major: major, value: value, text: text)) }
            current = []
        }
        for (lat, lon) in coordinates {
            let projected = calibration.geometry.project(latitude: lat, longitude: lon)
            let point = calibration.photoPoint(projected.point)
            guard projected.visible, point.isFinite else { finish(); previous = nil; continue }
            guard let frame else { current.append(point); continue }
            defer { previous = point }
            guard let previous, let (start, end) = clip(previous, point, to: frame) else { finish(); continue }
            if let last = current.last, hypot(last.x - start.x, last.y - start.y) > 1e-5 { finish() }
            if current.isEmpty { current.append(start) }
            current.append(end)
        }
        finish()
        return result
    }
    /// Liang–Barsky also retains a crossing when both endpoints are outside a crop.
    static func clip(_ a: PixelPoint, _ b: PixelPoint, to frame: CGSize) -> (PixelPoint, PixelPoint)? {
        let dx = b.x - a.x, dy = b.y - a.y
        var low = 0.0, high = 1.0
        for (direction, distance) in [(-dx, a.x), (dx, frame.width - a.x), (-dy, a.y), (dy, frame.height - a.y)] {
            if abs(direction) < 1e-12 {
                if distance < 0 { return nil }
            } else if direction < 0 { low = max(low, distance / direction) }
            else { high = min(high, distance / direction) }
            if low > high { return nil }
        }
        return (PixelPoint(a.x + low * dx, a.y + low * dy), PixelPoint(a.x + high * dx, a.y + high * dy))
    }
    public static func colorize(_ raster: HeightRaster, palette: String, photo: PhotoPixels? = nil, style: ProjectStyle = ProjectStyle()) -> PhotoPixels {
        let colors = (palettes[palette] ?? palettes["terrain"]!).map { hex -> [Double] in
            let value = UInt32(hex.dropFirst(), radix: 16)!
            return [Double((value >> 16) & 255), Double((value >> 8) & 255), Double(value & 255)]
        }
        let reliefAtlas = style.isReliefAtlas && palette == "relief_atlas"
        let stops = reliefAtlas ? [0, 0.23, 0.41, 0.52, 0.64, 0.82, 1] : [-9.0, -4, -1.5, 0, 2, 5, 9]
        let cartographic = (style.art == "topographic" && palette == "wilderness") || (style.art == "redalert" && palette == "redalert")
        var heightCenter = 0.0, heightSpan = 1.0
        var values = raster.values.map(Double.init), shades = [Double](repeating: 1, count: values.count), cliffs = [Double](repeating: 0, count: values.count)
        if reliefAtlas {
            let local = values.filter(\.isFinite).sorted()
            if !local.isEmpty {
                let low = percentile(local, 0.01), high = percentile(local, 0.99)
                heightCenter = (low + high) / 2; heightSpan = max(1, high - low)
                shades = reliefShades(raster, heights: values, photo: photo)
            }
        } else if cartographic {
            let valid = values.map { $0.isFinite ? 1.0 : 0 }, weights = gaussian(valid, width: raster.width, height: raster.height, sigma: 1.1)
            let blurred = gaussian(values.map { $0.isFinite ? $0 : 0 }, width: raster.width, height: raster.height, sigma: 1.1)
            let smooth = zip(blurred, weights).map { $0 / max(1e-6, $1) }, interval = style.contourInterval ?? raster.automaticInterval
            var dx = shades, dy = shades, slopes: [Double] = []
            for y in 0..<raster.height { for x in 0..<raster.width {
                let i = y * raster.width + x, left = max(0, x - 1), right = min(raster.width - 1, x + 1), top = max(0, y - 1), bottom = min(raster.height - 1, y + 1)
                dx[i] = (smooth[y * raster.width + right] - smooth[y * raster.width + left]) / Double(max(1, right - left))
                dy[i] = (smooth[bottom * raster.width + x] - smooth[top * raster.width + x]) / Double(max(1, bottom - top))
                if valid[i] > 0 { slopes.append(hypot(dx[i], dy[i])) }
                values[i] = (floor(smooth[i] / interval) + 0.5) * interval
            } }
            slopes.sort(); let scale = max(0.01, slopes.isEmpty ? 0 : slopes[Int(Double(slopes.count - 1) * 0.9)])
            for i in shades.indices {
                if style.art == "redalert" { cliffs[i] = min(0.88, max(0, (hypot(dx[i], dy[i]) / scale - 0.55) / 0.65)); shades[i] = min(1.12, max(0.68, 0.97 + (-dx[i] - dy[i]) * 0.14 / scale)) }
                else { shades[i] = min(1.04, max(0.87, 0.97 + (-dx[i] - dy[i]) * 0.045 / scale)) }
            }
        } else if let photo, let sample = try? photo.resized(maximum: max(raster.width, raster.height)) {
            var luminance: [Double] = [], selected: [Double] = []
            for y in 0..<raster.height { for x in 0..<raster.width {
                let i = y * raster.width + x, p = (min(sample.height - 1, y * sample.height / raster.height) * sample.width + min(sample.width - 1, x * sample.width / raster.width)) * 4
                let light = Double(sample.rgba[p]) * 0.2126 + Double(sample.rgba[p + 1]) * 0.7152 + Double(sample.rgba[p + 2]) * 0.0722
                luminance.append(light); if values[i].isFinite { selected.append(light) }
            } }
            selected.sort(); let reference = max(25.5, selected.isEmpty ? 255 : selected[Int(Double(selected.count - 1) * 0.9)]), floor = palette == "wilderness" ? 0.55 : 0.18
            shades = luminance.map { floor + (1 - floor) * min(1, max(0, $0 / reference)) }
        }
        var rgba = [UInt8](repeating: 0, count: raster.values.count * 4)
        for (index, height) in values.enumerated() where raster.values[index].isFinite {
            let value = reliefAtlas ? (height - heightCenter) / heightSpan + 0.5 : height
            let h = min(stops[6], max(stops[0], value)), upper = (1..<stops.count).first { h <= stops[$0] } ?? 6, lower = upper - 1
            let fraction = (h - stops[lower]) / (stops[upper] - stops[lower])
            for channel in 0..<3 {
                var color = colors[lower][channel] * (1 - fraction) + colors[upper][channel] * fraction
                if reliefAtlas {
                    let pigment = color.rounded(.toNearestOrEven), shade = shades[index]
                    color = pigment * (1 + min(shade, 0)) + (255 - pigment) * max(shade, 0)
                    rgba[index * 4 + channel] = UInt8(color.rounded(.toNearestOrEven))
                } else {
                    if cliffs[index] > 0 { color = color * (1 - cliffs[index]) + [132.0, 115, 87][channel] * cliffs[index] }
                    rgba[index * 4 + channel] = UInt8(min(255, max(0, (color * shades[index]).rounded())))
                }
            }
            rgba[index * 4 + 3] = 255
        }
        return PhotoPixels(width: raster.width, height: raster.height, rgba: rgba)
    }
    private static func percentile(_ sorted: [Double], _ fraction: Double) -> Double {
        let position = Double(sorted.count - 1) * fraction, lower = Int(position)
        return sorted[lower] + (sorted[min(lower + 1, sorted.count - 1)] - sorted[lower]) * (position - Double(lower))
    }
    private static func reliefShades(_ raster: HeightRaster, heights: [Double], photo: PhotoPixels?) -> [Double] {
        let width = raster.width, height = raster.height
        var slopes = [Double](repeating: 0, count: heights.count)
        guard width > 1, height > 1 else { return slopes }
        let valid = heights.map { $0.isFinite ? 1.0 : 0 }
        let weights = NativeCompute.gaussian(valid, width: width, height: height, sigma: 1.1)
        let blurred = NativeCompute.gaussian(heights.map { $0.isFinite ? $0 : 0 }, width: width, height: height, sigma: 1.1)
        let smooth = zip(blurred, weights).map { $0 / max($1, 1e-6) }
        var validSlopes: [Double] = []
        validSlopes.reserveCapacity(heights.count)
        for y in 0..<height {
            let above = max(0, y - 1), below = min(height - 1, y + 1)
            for x in 0..<width {
                let left = max(0, x - 1), right = min(width - 1, x + 1), i = y * width + x
                let dx = (smooth[y * width + right] - smooth[y * width + left]) / Double(right - left)
                let dy = (smooth[below * width + x] - smooth[above * width + x]) / Double(below - above)
                slopes[i] = dx + dy
                if valid[i] != 0 { validSlopes.append(abs(slopes[i])) }
            }
        }
        let reference = max(0.005, percentile(validSlopes.sorted(), 0.9))
        var shades = slopes.map { 0.38 * tanh(1.1 * $0 / reference) }
        if let photo, let sample = try? photo.resized(maximum: max(width, height)) {
            let gray = sample.gray
            let luminance = shades.indices.map { index in
                let x = min(sample.width - 1, (index % width) * sample.width / width)
                let y = min(sample.height - 1, (index / width) * sample.height / height)
                return Double(gray[y * sample.width + x])
            }
            let base = NativeCompute.gaussian(luminance, width: width, height: height, sigma: max(1.5, Double(min(width, height)) * 0.004))
            for i in shades.indices { shades[i] += (luminance[i] - base[i]) * (0.9 / 255) }
        }
        return shades.map { min(0.34, max(-0.42, $0)) }
    }
    private static func gaussian(_ values: [Double], width: Int, height: Int, sigma: Double) -> [Double] {
        let radius = Int(ceil(sigma * 4)), weights = (-Int(ceil(sigma * 4))...Int(ceil(sigma * 4))).map { exp(-Double($0 * $0) / (2 * sigma * sigma)) }
        let norm = weights.reduce(0, +)
        func reflect(_ value: Int, _ size: Int) -> Int { if size <= 1 { return 0 }; let period = 2 * (size - 1), x = (value % period + period) % period; return x < size ? x : period - x }
        var buffer = values, output = values
        for y in 0..<height { for x in 0..<width { buffer[y * width + x] = (-radius...radius).reduce(0) { $0 + values[y * width + reflect(x + $1, width)] * weights[$1 + radius] } / norm } }
        for y in 0..<height { for x in 0..<width { output[y * width + x] = (-radius...radius).reduce(0) { $0 + buffer[reflect(y + $1, height) * width + x] * weights[$1 + radius] } / norm } }
        return output
    }
}

public enum FeatureGeometry {
    public static func ring(_ feature: Feature, factor: Double = 1, heights: [Double]? = nil) -> [(latitude: Double, longitude: Double)] {
        let center = surfaceVector(latitude: feature.latitude, longitude: feature.longitude), lon = feature.longitude * .pi / 180
        let east = SIMD3(-sin(lon), cos(lon), 0), north = simd_cross(center, east)
        let angle = feature.diameter / (2 * moonRadius) * factor
        return (0...96).map { step in let theta = Double(step) / 96 * 2 * .pi; return coordinates(cos(angle) * center + sin(angle) * (cos(theta) * north + sin(theta) * east)) }
    }
}
