import Foundation
import CoreBluetooth
import Darwin

let known = Set(["LHB-4E46AF68", "LHB-AA93717B"])
let serviceID = CBUUID(string: "00001523-1212-EFDE-1523-785FEABCD124")
let powerID = CBUUID(string: "00001525-1212-EFDE-1523-785FEABCD124")

final class Manager: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    let action: String
    let targets: Set<String>
    var central: CBCentralManager!
    var active: [UUID: CBPeripheral] = [:]
    var names: [UUID: String] = [:]
    var done = Set<String>()
    var passed = Set<String>()
    var wrote = Set<UUID>()
    var failed = false
    init(action: String, targets: Set<String>) { self.action = action; self.targets = targets }
    func line(_ s: String) { print(s); fflush(stdout) }
    func run() -> Int32 {
        central = CBCentralManager(delegate: self, queue: .main)
        let deadline = Date().addingTimeInterval(20)
        while Date() < deadline && done.count < targets.count && !failed {
            RunLoop.current.run(until: Date().addingTimeInterval(0.1))
        }
        central.stopScan()
        for p in active.values { central.cancelPeripheralConnection(p) }
        for n in targets.subtracting(done).sorted() { line("\(n): timed out") }
        line("Completed \(passed.count)/\(targets.count)")
        return passed == targets ? 0 : 1
    }
    func finish(_ p: CBPeripheral, _ success: Bool, _ message: String) {
        guard let name = names[p.identifier], !done.contains(name) else { return }
        line("\(name): \(message)")
        done.insert(name)
        if success { passed.insert(name) }
        central.cancelPeripheralConnection(p)
    }
    func centralManagerDidUpdateState(_ c: CBCentralManager) {
        if c.state == .poweredOn { c.scanForPeripherals(withServices: nil, options: nil) }
        else if c.state == .unauthorized || c.state == .unsupported || c.state == .poweredOff {
            line("Bluetooth unavailable (state \(c.state.rawValue)); check permissions and power.")
            failed = true
        }
    }
    func centralManager(_ c: CBCentralManager, didDiscover p: CBPeripheral, advertisementData: [String: Any], rssi: NSNumber) {
        let name = ((advertisementData[CBAdvertisementDataLocalNameKey] as? String) ?? p.name ?? "").uppercased()
        guard targets.contains(name), !names.values.contains(name) else { return }
        names[p.identifier] = name
        active[p.identifier] = p
        p.delegate = self
        line("\(name): discovered")
        c.connect(p)
    }
    func centralManager(_ c: CBCentralManager, didConnect p: CBPeripheral) { p.discoverServices([serviceID]) }
    func centralManager(_ c: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) { finish(p, false, "connection failed: \(String(describing: error))") }
    func centralManager(_ c: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        if let name = names[p.identifier], !done.contains(name) { finish(p, false, "disconnected before verification") }
    }
    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard error == nil, let svc = p.services?.first(where: {$0.uuid == serviceID}) else { finish(p, false, "power service unavailable"); return }
        p.discoverCharacteristics([powerID], for: svc)
    }
    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        guard error == nil, let ch = s.characteristics?.first(where: {$0.uuid == powerID}) else { finish(p, false, "power characteristic unavailable"); return }
        if action == "status" {
            guard ch.properties.contains(.read) else { finish(p, false, "firmware has no readable power state"); return }
            p.readValue(for: ch)
        } else {
            let byte: UInt8 = action == "wake" ? 1 : action == "sleep" ? 0 : 2
            guard ch.properties.contains(.write) else { finish(p, false, "acknowledged write unsupported"); return }
            p.writeValue(Data([byte]), for: ch, type: .withResponse)
        }
    }
    func peripheral(_ p: CBPeripheral, didWriteValueFor ch: CBCharacteristic, error: Error?) {
        guard error == nil else { finish(p, false, "write error: \(String(describing: error))"); return }
        wrote.insert(p.identifier)
        if ch.properties.contains(.read) {
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) { p.readValue(for: ch) }
        } else { finish(p, true, "command acknowledged; physical state not readable") }
    }
    func peripheral(_ p: CBPeripheral, didUpdateValueFor ch: CBCharacteristic, error: Error?) {
        guard error == nil, let b = ch.value?.first else { finish(p, false, "power state read failed"); return }
        let state = b == 0 ? "sleep" : b == 2 ? "standby" : [1,9,11].contains(b) ? "wake" : "unknown"
        let ok = action == "status" || state == action
        finish(p, ok, "state=\(state) (0x\(String(b,radix:16)))" + (ok ? "" : "; requested \(action), not confirmed"))
    }
}
let args = Array(CommandLine.arguments.dropFirst())
guard let action = args.first, ["status","wake","sleep","standby"].contains(action) else {
    print("Usage: LighthousePower status|wake|sleep|standby [known station name]"); exit(2)
}
let targets = args.count == 1 ? known : Set(args.dropFirst().map {$0.uppercased()})
guard !targets.isEmpty, targets.isSubset(of: known) else { print("Refusing unknown station; only configured local stations allowed."); exit(2) }
exit(Manager(action: action, targets: targets).run())
