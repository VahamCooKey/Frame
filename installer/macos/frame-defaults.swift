import AppKit
import CoreServices
import UniformTypeIdentifiers

let app = URL(fileURLWithPath: "/Applications/Frame.app", isDirectory: true)
let extensions: [String: [String]] = [
    "video": ["mkv", "mp4", "m4v", "avi", "mov", "webm", "wmv", "flv", "ts", "m2ts", "mpg", "mpeg", "ogv", "3gp"],
    "audio": ["mp3", "m4a", "flac", "wav", "aac", "ogg", "opus"]
]
guard CommandLine.arguments.count == 2, let formats = extensions[CommandLine.arguments[1]] else { exit(2) }
guard LSRegisterURL(app as CFURL, true) == noErr else { exit(1) }

let workspace = NSWorkspace.shared
let category: UTType = CommandLine.arguments[1] == "video" ? .movie : .audio
var visited = Set<String>()
var failed = false
for ext in formats {
    guard let type = UTType(filenameExtension: ext), type.conforms(to: category) else {
        NSLog("Frame: no supported media type for .%@", ext)
        failed = true
        continue
    }
    guard visited.insert(type.identifier).inserted else { continue }
    if workspace.urlForApplication(toOpen: type)?.standardizedFileURL.path == app.path { continue }
    var finished = false
    workspace.setDefaultApplication(at: app, toOpen: type) { error in
        if let error {
            NSLog("Frame: default for .%@: %@", ext, error.localizedDescription)
            failed = true
        }
        finished = true
    }
    while !finished { RunLoop.current.run(until: Date(timeIntervalSinceNow: 0.1)) }
}
exit(failed ? 1 : 0)
