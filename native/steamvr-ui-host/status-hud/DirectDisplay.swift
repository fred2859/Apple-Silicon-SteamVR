import AppKit

// Once PICO takes control, only a new HUD session may resume native writes.
// XR remains the source of truth even if the desktop process exits.
final class DisplaySession {
    private var picoOwned = false
    func permitsNative(picoRunning: Bool) -> Bool {
        picoOwned = picoOwned || picoRunning
        return !picoOwned
    }
}

// All cached state and UI callbacks belong to the main thread. Only the serial
// worker enters IOKit/CoreGraphics. A request always rechecks the displayed mode.
final class DirectDisplay: HeadsetRefreshProvider {
    private let fallback: HeadsetRefreshReadback
    private let allowed: () -> Bool
    private let sample: () -> DirectState
    private let apply: (DirectState, Int32) -> Int32
    private let worker = DispatchQueue(label: "local.mvr.index.panel")
    private var state: DirectState?
    private var busy = false
    private var polling = false
    private var generation = 0
    private var timer: Timer?
    private(set) var confirmedRequest = false
    private static let rates = [80,90,120,144]

    init(directory: URL, allowed: @escaping () -> Bool,
         sample: @escaping () -> DirectState = directRead,
         apply: @escaping (DirectState, Int32) -> Int32 = directApply) {
        fallback = HeadsetRefreshReadback(directory: directory)
        self.allowed = allowed
        self.sample = sample
        self.apply = apply
    }
    deinit { timer?.invalidate() }

    func start(_ notify: @escaping () -> Void) {
        timer?.invalidate()
        let timer = Timer(timeInterval: 1, repeats: true) { [weak self] _ in self?.poll(notify) }
        self.timer = timer
        RunLoop.main.add(timer, forMode: .common)
        poll(notify)
    }
    private func revoke() {
        generation &+= 1
        state = nil
        confirmedRequest = false
    }
    func poll(_ notify: @escaping () -> Void) {
        guard allowed() else { revoke(); notify(); return }
        guard !busy && !polling else { return }
        polling = true
        let ticket = generation
        worker.async { [self] in
            let result = sample()
            DispatchQueue.main.async { [self] in
                polling = false
                guard !busy, ticket == generation else { return }
                if allowed() { state = result } else { revoke() }
                notify()
            }
        }
    }
    func readRefresh() -> HeadsetRefresh? {
        // Observe route changes even when the direct display supplies the active rate.
        let nativeAllowed = allowed()
        let readback = fallback.readRefresh()
        if !nativeAllowed {
            revoke()
            return readback
        }
        guard let s = state, s.display != 0, s.mask < 16 else { return readback }
        let modes = Self.rates.enumerated().compactMap { i,hz in s.mask & (1 << i) != 0 ? hz : nil }
        let result = HeadsetRefresh(activeHz: s.rate, selectableHz: modes,
                                    ownerID: "index:\(s.display)", ownsIndex: true)
        return result.selectedMode == nil ? readback : result
    }
    func requestRefresh(_ hz: Int, completion: @escaping () -> Void) {
        confirmedRequest = false
        guard !busy, let current = readRefresh(), current.ownsIndex,
              current.selectableHz.contains(hz), let expected = state else { completion(); return }
        busy = true
        generation &+= 1
        let ticket = generation
        worker.async { [self] in
            let ok = apply(expected, Int32(hz)) == 1
            let result = sample()
            DispatchQueue.main.async { [self] in
                busy = false
                if allowed() && generation == ticket {
                    state = result
                    confirmedRequest = ok && result.display == expected.display && readRefresh()?.selectedMode == hz
                } else { revoke() }
                completion()
            }
        }
    }
}
