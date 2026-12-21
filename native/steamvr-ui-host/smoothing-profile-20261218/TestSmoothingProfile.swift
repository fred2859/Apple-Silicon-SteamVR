import Foundation

@main
struct TestSmoothingProfile {
    private struct Reference: Decodable {
        let motion_smoothing_modes: [String: Int32]
    }

    static func main() throws {
        let arguments = CommandLine.arguments
        precondition(arguments.count == 3, "Pass the pinned default.vrsettings and perapp-reference.json")
        let defaults = try Data(contentsOf: URL(fileURLWithPath: arguments[1]))
        let reference = try JSONDecoder().decode(Reference.self, from: Data(contentsOf: URL(fileURLWithPath: arguments[2])))
        let native = capability()
        let off = """
        {"steamvr":{"motionSmoothing":false}}
        """
        let on = """
        {"steamvr":{"motionSmoothing":true}}
        """
        var checks = 0

        func check(_ passed: Bool, _ label: String) {
            checks += 1
            precondition(passed, label)
        }

        func profile(_ app: String, user: String? = nil, defaults source: Data? = nil) throws -> SmoothingProfile {
            try SmoothingProfile.decode(
                referenceDefaults: source ?? defaults,
                userSettings: user.map { Data($0.utf8) },
                applicationSettings: Data(app.utf8)
            )
        }

        func rejected(_ app: String, user: String? = nil, defaults source: Data? = nil) -> Bool {
            (try? profile(app, user: user, defaults: source)) == nil
        }

        let cases: [(String, SmoothingProfile.Override, SmoothingProfile.EffectiveMode, SmoothingProfile.EffectiveMode)] = [
            ("global_", .useGlobal, .off, .adaptive),
            ("on", .forceOn, .adaptive, .adaptive),
            ("off", .forceOff, .off, .off),
            ("always_on", .alwaysOn, .alwaysOn, .alwaysOn)
        ]
        for (key, appOverride, onGlobalOff, onGlobalOn) in cases {
            let value = reference.motion_smoothing_modes[key]
            check(value == appOverride.rawValue, "Pinned override mismatch for \(key)")
            let app = "{\"smoothing\":\(appOverride.rawValue),\"disable_async_reprojection\":false,\"resolution\":100}"
            let defaultProfile = try profile(app)
            let globalOff = try profile(app, user: off)
            let globalOn = try profile(app, user: on)
            check(defaultProfile.globalEnabled && defaultProfile.applicationOverride == appOverride, "Pinned default and saved override for \(key)")
            check(defaultProfile.effectiveMode(capability: native, currentDriverGeneration: 7) == onGlobalOn, "Pinned global inheritance for \(key)")
            check(!globalOff.globalEnabled && globalOff.effectiveMode(capability: native, currentDriverGeneration: 7) == onGlobalOff, "Global off precedence for \(key)")
            check(globalOn.globalEnabled && globalOn.effectiveMode(capability: native, currentDriverGeneration: 7) == onGlobalOn, "Global on precedence for \(key)")
        }

        let selected = try profile(#"{"smoothing":3,"disable_async_reprojection":null}"#, user: #"{"steamvr":{"ipd":0.06}}"#)
        check(selected.globalEnabled && selected.effectiveMode(capability: native, currentDriverGeneration: 7) == .alwaysOn, "Unrelated user fields and null async state")
        let disabledAsync = try profile(#"{"smoothing":3,"disable_async_reprojection":true}"#)
        check(disabledAsync.applicationOverride == .alwaysOn && disabledAsync.effectiveMode(capability: native, currentDriverGeneration: 7) == nil, "Async suppression preserves saved choice")
        for app in ["{}", #"{"smoothing":null}"#] {
            let unavailable = try profile(app)
            check(unavailable.applicationOverride == nil && unavailable.effectiveMode(capability: native, currentDriverGeneration: 7) == nil, "Absent override is distinct from zero")
        }

        for app in ["null", "[]", "{", #"{"smoothing":-1}"#, #"{"smoothing":4}"#,
                    #"{"smoothing":4294967296}"#, #"{"smoothing":1.5}"#, #"{"smoothing":"0"}"#,
                    #"{"smoothing":true}"#, #"{"smoothing":3,"disable_async_reprojection":0}"#] {
            check(rejected(app), "Malformed app settings accepted: \(app)")
        }
        let useGlobal = #"{"smoothing":0}"#
        for user in ["null", "[]", "{", #"{"steamvr":null}"#, #"{"steamvr":[]}"#,
                     #"{"steamvr":{"motionSmoothing":null}}"#, #"{"steamvr":{"motionSmoothing":1}}"#,
                     #"{"steamvr":{"motionSmoothing":"true"}}"#] {
            check(rejected(useGlobal, user: user), "Malformed global settings accepted: \(user)")
        }
        check(rejected(useGlobal, defaults: Data("{}".utf8)), "Missing reference default accepted")

        let unavailable: [SmoothingProfile.Capability?] = [
            nil, capability(route: .picoConnect), capability(route: .indexViaPico), capability(route: .unknown),
            capability(connected: false), capability(simulated: true), capability(supported: false),
            capability(generation: 8), capability(generation: 0)
        ]
        for route in unavailable {
            check(selected.effectiveMode(capability: route, currentDriverGeneration: 7) == nil, "Unqualified capability accepted")
        }
        check(selected.effectiveMode(capability: capability(generation: 0), currentDriverGeneration: 0) == nil, "Zero generation accepted")
        print("PASS \(checks) smoothing profile checks against SteamVR build 27046145")
    }

    private static func capability(
        route: SmoothingProfile.Capability.Route = .nativeIndex,
        generation: UInt64 = 7,
        connected: Bool = true,
        simulated: Bool = false,
        supported: Bool = true
    ) -> SmoothingProfile.Capability {
        .init(route: route, driverGeneration: generation, connected: connected, simulated: simulated, motionSmoothingSupported: supported)
    }
}
