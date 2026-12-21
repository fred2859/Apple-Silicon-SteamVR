import Foundation

struct SmoothingProfile: Equatable {
    // The OpenVR native override and the pinned GetAppSettings field both
    // represent a setting choice. The global bool only selects adaptive/on or off.
    enum Override: Int32, Decodable {
        case useGlobal = 0
        case forceOn = 1
        case forceOff = 2
        case alwaysOn = 3
    }

    enum EffectiveMode: Equatable {
        case adaptive, off, alwaysOn
    }

    struct Capability {
        enum Route {
            case nativeIndex, picoConnect, indexViaPico, unknown
        }

        let route: Route
        let driverGeneration: UInt64
        let connected: Bool
        let simulated: Bool
        let motionSmoothingSupported: Bool
    }

    let globalEnabled: Bool
    let applicationOverride: Override?
    let asyncReprojectionDisabled: Bool?

    // The runtime supplies a selected app's existing GetAppSettings payload.
    // This decoder does not look up app identities or read/write live files.
    static func decode(
        referenceDefaults: Data,
        userSettings: Data?,
        applicationSettings: Data
    ) throws -> Self {
        let decoder = JSONDecoder()
        let defaults = try decoder.decode(SettingsDocument.self, from: referenceDefaults)
        guard let defaultEnabled = defaults.steamvr?.motionSmoothing else {
            throw DecodingError.keyNotFound(
                SteamVRSettings.CodingKeys.motionSmoothing,
                .init(codingPath: [SettingsDocument.CodingKeys.steamvr], debugDescription: "Missing reference global smoothing default")
            )
        }
        let user = try userSettings.map { try decoder.decode(SettingsDocument.self, from: $0) }
        let application = try decoder.decode(ApplicationSettings.self, from: applicationSettings)
        return Self(
            globalEnabled: user?.steamvr?.motionSmoothing ?? defaultEnabled,
            applicationOverride: application.smoothing,
            asyncReprojectionDisabled: application.disableAsyncReprojection
        )
    }

    func effectiveMode(capability: Capability?, currentDriverGeneration: UInt64) -> EffectiveMode? {
        guard let capability,
              currentDriverGeneration != 0, capability.driverGeneration == currentDriverGeneration,
              capability.route == .nativeIndex, capability.connected, !capability.simulated,
              capability.motionSmoothingSupported, asyncReprojectionDisabled != true,
              let applicationOverride else { return nil }

        switch applicationOverride {
        case .useGlobal: return globalEnabled ? .adaptive : .off
        case .forceOn: return .adaptive
        case .forceOff: return .off
        case .alwaysOn: return .alwaysOn
        }
    }

    private struct SettingsDocument: Decodable {
        enum CodingKeys: CodingKey { case steamvr }
        let steamvr: SteamVRSettings?

        init(from decoder: Decoder) throws {
            let values = try decoder.container(keyedBy: CodingKeys.self)
            steamvr = values.contains(.steamvr) ? try values.decode(SteamVRSettings.self, forKey: .steamvr) : nil
        }
    }

    private struct SteamVRSettings: Decodable {
        enum CodingKeys: CodingKey { case motionSmoothing }
        let motionSmoothing: Bool?

        init(from decoder: Decoder) throws {
            let values = try decoder.container(keyedBy: CodingKeys.self)
            motionSmoothing = values.contains(.motionSmoothing) ? try values.decode(Bool.self, forKey: .motionSmoothing) : nil
        }
    }

    private struct ApplicationSettings: Decodable {
        enum CodingKeys: String, CodingKey {
            case smoothing
            case disableAsyncReprojection = "disable_async_reprojection"
        }
        let smoothing: Override?
        let disableAsyncReprojection: Bool?
    }
}
