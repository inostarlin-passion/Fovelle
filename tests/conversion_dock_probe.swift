import AppKit
import Foundation

struct ProbeError: Error, CustomStringConvertible {
    let description: String
    init(_ description: String) { self.description = description }
}

func verify(_ condition: @autoclosure () -> Bool, _ message: String) throws {
    if !condition() { throw ProbeError(message) }
}

func tick() {
    RunLoop.current.run(until: Date(timeIntervalSinceNow: 0.01))
}

func stop(_ process: Process) {
    if process.isRunning {
        process.terminate()
        let deadline = Date(timeIntervalSinceNow: 2)
        while process.isRunning && Date() < deadline { tick() }
        if process.isRunning { kill(process.processIdentifier, SIGKILL) }
    }
    process.waitUntilExit()
}

func environment(platform: String?, profile: URL) -> [String: String] {
    let inherited = ProcessInfo.processInfo.environment
    var env = inherited.filter {
        !$0.key.hasPrefix("QT_") && !$0.key.hasPrefix("DYLD_") && !$0.key.hasPrefix("FOVELLE_")
    }
    if let core = inherited["FOVELLE_TEST_QT_CORE"] {
        // The build-tree binary uses the SDK frameworks. The deployed test omits this override.
        let parts = URL(fileURLWithPath: core).pathComponents
        if let framework = parts.firstIndex(where: { $0.hasSuffix(".framework") }) {
            env["DYLD_FRAMEWORK_PATH"] = NSString.path(withComponents: Array(parts[..<framework]))
        }
    }
    env["QT_QPA_PLATFORM"] = platform
    env["CFFIXED_USER_HOME"] = profile.path
    env["FOVELLE_DEPLOYMENT_PROBE"] = "1"
    env["FOVELLE_DISABLE_AUTO_UPDATE_CHECK"] = "1"
    return env
}

func launch(_ binary: URL, _ arguments: [String], _ env: [String: String],
            input: Any = FileHandle.nullDevice, output: Any = FileHandle.nullDevice) throws -> Process {
    let process = Process()
    process.executableURL = binary
    process.arguments = arguments
    process.environment = env
    process.standardInput = input
    process.standardOutput = output
    process.standardError = FileHandle.standardError
    try process.run()
    return process
}

func checkWorker(_ binary: URL, _ env: [String: String]) throws {
    let input = Pipe()
    let worker = try launch(binary, ["--conversion-worker"], env, input: input)
    defer { stop(worker) }
    // Wait in the real worker startup path before sending EOF.
    let deadline = Date(timeIntervalSinceNow: 1.25)
    var appeared = false
    while worker.isRunning && Date() < deadline {
        if NSRunningApplication(processIdentifier: worker.processIdentifier)?.activationPolicy == .regular {
            appeared = true
        }
        tick()
    }
    try verify(worker.isRunning, "Worker quit before it could accept input")
    try input.fileHandleForWriting.close()
    let exitDeadline = Date(timeIntervalSinceNow: 2)
    while worker.isRunning && Date() < exitDeadline { tick() }
    try verify(!worker.isRunning, "Worker did not exit on EOF")
    try verify(!appeared, "Worker registered as a regular Dock application")
}

func waitForMainRegistration(_ main: Process) throws {
    let deadline = Date(timeIntervalSinceNow: 4)
    while main.isRunning && Date() < deadline {
        if NSRunningApplication(processIdentifier: main.processIdentifier)?.activationPolicy == .regular {
            return
        }
        tick()
    }
    throw ProbeError("The real main application did not register as a regular Cocoa app")
}

func runConversion(_ binary: URL, _ app: URL, _ env: [String: String],
                   _ options: [String: Any]) throws -> [String: Any] {
    func runningInBundle() -> [NSRunningApplication] {
        NSWorkspace.shared.runningApplications.filter {
            $0.executableURL?.resolvingSymlinksInPath() == binary && $0.bundleURL?.resolvingSymlinksInPath() == app
        }
    }
    let baseline = Set(runningInBundle().map(\.processIdentifier))
    let input = Pipe()
    let output = Pipe()
    let parent = try launch(binary, ["--conversion-run"], env, input: input, output: output)
    defer { stop(parent) }
    try input.fileHandleForWriting.write(contentsOf: JSONSerialization.data(withJSONObject: options))
    try input.fileHandleForWriting.close()
    var regularProcesses = Set<pid_t>()
    let deadline = Date(timeIntervalSinceNow: 25)
    while parent.isRunning && Date() < deadline {
        tick()
        for item in runningInBundle() where !baseline.contains(item.processIdentifier)
            && item.activationPolicy == .regular {
            regularProcesses.insert(item.processIdentifier)
        }
    }
    try verify(!parent.isRunning, "Conversion did not exit")
    try verify(parent.terminationStatus == 0, "Conversion exited with \(parent.terminationStatus)")
    try verify(regularProcesses.isEmpty, "Conversion registered regular processes: \(regularProcesses)")
    let data = output.fileHandleForReading.readDataToEndOfFile()
    guard let result = try JSONSerialization.jsonObject(with: data) as? [String: Any] else {
        throw ProbeError("Conversion did not return a JSON object")
    }
    return result
}

func checkPixels(_ svgOutput: URL, _ pngOutput: URL) throws {
    guard let text = NSBitmapImageRep(data: try Data(contentsOf: svgOutput)),
          let raster = NSBitmapImageRep(data: try Data(contentsOf: pngOutput)) else {
        throw ProbeError("Published images cannot be decoded")
    }
    try verify(text.pixelsWide == 120 && text.pixelsHigh == 64, "Wrong SVG output dimensions")
    guard let background = text.colorAt(x: 110, y: 4)?.usingColorSpace(.sRGB) else {
        throw ProbeError("SVG output has no readable background")
    }
    try verify(background.redComponent > 0.9 && background.greenComponent > 0.9
           && background.blueComponent > 0.9, "SVG background is not white")
    var darkPixels = 0
    for y in 6..<56 {
        for x in 4..<100 {
            if let rgb = text.colorAt(x: x, y: y)?.usingColorSpace(.sRGB), rgb.redComponent < 0.3 {
                darkPixels += 1
            }
        }
    }
    try verify(darkPixels > 50, "SVG text glyphs were not drawn")
    try verify(raster.pixelsWide == 8 && raster.pixelsHigh == 6, "Wrong raster output dimensions")
    var channels = [Int](repeating: 0, count: raster.samplesPerPixel)
    raster.getPixel(&channels, atX: 4, y: 3)
    try verify(raster.bitsPerSample == 8 && channels.prefix(3).elementsEqual([22, 155, 39]),
               "Raster output samples changed: \(channels)")
}

func checkConversion(_ binary: URL, _ app: URL, _ env: [String: String], _ root: URL) throws {
    let svg = root.appendingPathComponent("text.svg")
    let png = root.appendingPathComponent("raster.png")
    let markup = Data("""
    <svg xmlns="http://www.w3.org/2000/svg" width="120" height="64">
      <rect width="120" height="64" fill="white"/>
      <text x="8" y="45" font-family="sans-serif" font-size="28" fill="black">Fonts</text>
    </svg>
    """.utf8)
    let image = Data(base64Encoded: "iVBORw0KGgoAAAANSUhEUgAAAAgAAAAGCAIAAABxZ0isAAAAAXNSR0IArs4c6QAAABFJREFUeJxjEJutjhUxDKQEANuLKIG3szKXAAAAAElFTkSuQmCC")!
    try markup.write(to: svg)
    try image.write(to: png)
    let sources = [svg.path, png.path]
    let options: [String: Any] = [
        "sources": sources, "directory": root.path, "target": "png", "batch": true,
        "approved": true, "sizeMode": "original",
    ]
    var probe = options
    probe["probe"] = true
    let plan = try runConversion(binary, app, env, probe)
    try verify(plan["outputCount"] as? Int == 2, "Preflight did not accept both sources: \(plan)")
    let result = try runConversion(binary, app, env, options)
    let rows = result["results"] as? [[String: Any]] ?? []
    try verify(rows.count == 2 && rows.allSatisfy { $0["status"] as? String == "published" },
               "Batch output failed: \(result)")
    let svgContents = try Data(contentsOf: svg)
    let pngContents = try Data(contentsOf: png)
    try verify(svgContents == markup && pngContents == image, "Conversion changed a source")
    print("PASS DD04 preflight and mixed batch produced two outputs without a Dock registration")
    try checkPixels(root.appendingPathComponent("text-converted.png"),
                    root.appendingPathComponent("raster-converted.png"))
    print("PASS DD05 SVG text and raster pixels")
}

func main() throws {
    try verify(CommandLine.arguments.count == 2, "Usage: swift conversion_dock_probe.swift /path/to/Fovelle.app")
    let app = URL(fileURLWithPath: CommandLine.arguments[1]).resolvingSymlinksInPath()
    let binary = app.appendingPathComponent("Contents/MacOS/Fovelle")
    let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
    try FileManager.default.createDirectory(at: root, withIntermediateDirectories: false)
    defer { try? FileManager.default.removeItem(at: root) }
    let profile = root.appendingPathComponent("profile")
    try FileManager.default.createDirectory(at: profile, withIntermediateDirectories: false)
    let cocoa = environment(platform: "cocoa", profile: profile)
    let cases: [(String, () throws -> Void)] = [
        ("DD01 worker startup with platform unset", { try checkWorker(binary, environment(platform: nil, profile: profile)) }),
        ("DD02 worker startup with Cocoa inherited", { try checkWorker(binary, cocoa) }),
    ]
    var failed = false
    for (name, test) in cases {
        do {
            try test()
            print("PASS \(name)")
        } catch {
            print("FAIL \(name): \(error)")
            failed = true
        }
    }
    let viewer = try launch(binary, [], cocoa)
    defer { stop(viewer) }
    try waitForMainRegistration(viewer)
    print("PASS DD03 real Cocoa application is a regular Dock application")
    do {
        try checkConversion(binary, app, cocoa, root)
        try verify(NSRunningApplication(processIdentifier: viewer.processIdentifier)?.activationPolicy == .regular,
                   "The main application lost its regular Dock identity during conversion")
    } catch {
        print("FAIL DD04–DD05: \(error)")
        failed = true
    }
    if failed { throw ProbeError("Dock regression checks failed") }
}

do {
    try main()
} catch {
    fputs("\(error)\n", stderr)
    exit(1)
}
