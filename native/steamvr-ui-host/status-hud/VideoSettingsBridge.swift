import AppKit
import WebKit

// Register this only for a trusted, local SteamVR UI page. The WebKit page
// cannot set arbitrary native preferences or invoke arbitrary runtime methods.
final class VideoSettingsBridge: NSObject, WKScriptMessageHandlerWithReply {
    private let authority: ApplicationVideoSettings
    private let page: URL
    init(authority: ApplicationVideoSettings, page: URL) {
        self.authority = authority
        self.page = page
    }
    func userContentController(_ controller: WKUserContentController,
                               didReceive message: WKScriptMessage,
                               replyHandler: @escaping (Any?, String?) -> Void) {
        guard message.name == "mvrVideoSettings", message.frameInfo.isMainFrame,
              let url = message.frameInfo.request.url,
              url.scheme == "http", url.host == "127.0.0.1", url.port == page.port,
              url.path == page.path, url.user == nil, url.password == nil,
              message.frameInfo.securityOrigin.protocol == "http",
              message.frameInfo.securityOrigin.host == "127.0.0.1",
              message.frameInfo.securityOrigin.port == page.port,
              let body = message.body as? [String: Any],
              let op = body["op"] as? String else {
            replyHandler(nil, "Untrusted video settings request"); return
        }
        do {
            let encoded: Data
            if op == "read" && Set(body.keys) == ["op"] {
                encoded = try JSONEncoder().encode(authority.sharedState())
            } else {
                guard Set(body.keys) == ["op", "appKey", "session", "revision", "value"],
                      op == "setPhysicsDivisor" || op == "setDisplayHz" || op == "setAdvancedSettings",
                      let key = body["appKey"] as? String, key.utf8.count < 64,
                      let session = body["session"] as? String, UUID(uuidString: session) != nil,
                      JSONSerialization.isValidJSONObject(body) else {
                    replyHandler(nil, "Invalid video settings command"); return
                }
                let command = try JSONDecoder().decode(SharedVideoCommand.self, from: JSONSerialization.data(withJSONObject: body))
                encoded = try JSONEncoder().encode(authority.submitShared(command))
            }
            replyHandler(try JSONSerialization.jsonObject(with: encoded), nil)
        } catch {
            replyHandler(nil, "Invalid video settings payload")
        }
    }
}
