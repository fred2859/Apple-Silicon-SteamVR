import Foundation
import Darwin

@main
struct RefreshReadbackTest {
    static func main() throws {
        let directory = FileManager.default.temporaryDirectory
            .appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: false)
        defer { try? FileManager.default.removeItem(at: directory) }

        let pid = getpid()
        var processes = Set<pid_t>()
        var now = Date(timeIntervalSince1970: 1_000)
        let readback = HeadsetRefreshReadback(directory: directory, picoProcesses: { processes }, now: { now })
        let externalName = "pico-index-display-v1-\(pid)"

        func write(_ name: String, _ frequency: String, pid: pid_t, modified: Date) throws {
            let url = directory.appendingPathComponent(name)
            try Data("\(frequency) \(pid)\n".utf8).write(to: url)
            try FileManager.default.setAttributes([.modificationDate: modified], ofItemAtPath: url.path)
        }

        try write("gorilla-display-v1", "144", pid: pid, modified: now)
        precondition(readback.readRefresh()?.ownerID == "xr:\(pid)")
        now += 0.5
        processes.insert(pid)
        precondition(readback.readRefresh() == nil, "A route change invalidates the last generic heartbeat")

        now += 0.5
        try write("gorilla-display-v1", "90", pid: pid, modified: now)
        let genericExternal = readback.readRefresh()
        precondition(genericExternal?.activeHz == 90 && genericExternal?.ownerID == "xr:\(pid)")

        try write(externalName, "120", pid: pid, modified: now)
        let managed = readback.readRefresh()
        precondition(managed?.activeHz == 120 && managed?.ownerID == "pico-index:\(pid)")
        precondition(managed?.ownsIndex == false && managed?.selectableHz == [])

        now += 0.5
        try write(externalName, "110", pid: pid, modified: now)
        precondition(readback.readRefresh() == nil, "Loss of Index confirmation invalidates an older generic heartbeat")
        now += 0.5
        try write("gorilla-display-v1", "72", pid: pid, modified: now)
        precondition(readback.readRefresh()?.activeHz == 72, "Generic XR timing can recover independently")

        try write(externalName, "80", pid: pid, modified: now)
        precondition(readback.readRefresh()?.activeHz == 80)
        now += 0.5
        processes.removeAll()
        precondition(readback.readRefresh() == nil, "A departed process cannot own a fresh on-disk receipt")
        now += 0.5
        try write("gorilla-display-v1", "90", pid: pid, modified: now)
        precondition(readback.readRefresh()?.activeHz == 90)
        now += 3
        precondition(readback.readRefresh() == nil, "An expired heartbeat cannot supply physics timing")

        // A Status session started after PICO can use its receipt without a game heartbeat.
        let coldStart = HeadsetRefreshReadback(directory: directory, picoProcesses: { [pid] }, now: { now })
        try FileManager.default.removeItem(at: directory.appendingPathComponent("gorilla-display-v1"))
        try write(externalName, "144", pid: pid, modified: now)
        precondition(coldStart.readRefresh()?.activeHz == 144)
        print("PASS external receipt priority, route transitions, generic recovery, and cold start")
    }
}
