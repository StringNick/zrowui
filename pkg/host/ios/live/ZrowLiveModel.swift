// What the app hands over (`Live` and `WidgetCard` in live.blood), read by the app and by its widgets. Both programs are built from this file.
import ActivityKit
import AppIntents
import SwiftUI

enum ZrowState: String, Codable, Hashable {
    case busy = "Busy", asks = "Asks", done = "Done", failed = "Failed", paused = "Paused"
}

struct ZrowAction: Codable, Hashable {
    var id, title: String
    var destructive, guarded: Bool
}

struct ZrowLive: ActivityAttributes {
    struct ContentState: Codable, Hashable {
        var title, status, detail: String
        var state: ZrowState
        var progress: Double?
        var since_ms: Double
        var place: String
        var actions: [ZrowAction]
    }
    var id: String
}

struct ZrowRow: Codable, Hashable {
    var id, title, detail: String
    var state: ZrowState
    var since_ms: Double
    var place: String
    var actions: [ZrowAction]
}

struct ZrowCard: Codable, Hashable {
    var id, title, value, note: String
    var rows: [ZrowRow]
    var place: String
}

// A `SystemEvent` of the app, carried by a button or a link as its JSON.
enum ZrowEvent {
    static let scheme = "zrowui-tap"

    static func json(_ name: String, _ fields: [String: String]) -> String {
        guard let d = try? JSONSerialization.data(withJSONObject: [name: fields], options: .sortedKeys) else { return "{}" }
        return String(decoding: d, as: UTF8.self)
    }

    static func url(_ json: String) -> URL {
        var c = URLComponents()
        c.scheme = scheme
        c.host = "event"
        c.queryItems = [URLQueryItem(name: "e", value: json)]
        return c.url!
    }
}

// Runs in the process of the app, also for a button of a widget: the system starts the app without its window for it.
struct ZrowPress: LiveActivityIntent {
    static var title: LocalizedStringResource = "Press"
    static var isDiscoverable: Bool = false
    @Parameter(title: "Event") var event: String

    init() {}
    init(_ event: String) { self.event = event }

    func perform() async throws -> some IntentResult {
        await zrowPressed(event)
        return .result()
    }
}

// The same after the device is unlocked. How far a button is guarded belongs to its type.
struct ZrowGuardedPress: LiveActivityIntent {
    static var title: LocalizedStringResource = "Press"
    static var isDiscoverable: Bool = false
    static var authenticationPolicy: IntentAuthenticationPolicy = .requiresAuthentication
    @Parameter(title: "Event") var event: String

    init() {}
    init(_ event: String) { self.event = event }

    func perform() async throws -> some IntentResult {
        await zrowPressed(event)
        return .result()
    }
}

#if !ZROW_APP
func zrowPressed(_ event: String) async {}
#endif

enum ZrowShared {
    static func plist(_ key: String) -> String { Bundle.main.object(forInfoDictionaryKey: key) as? String ?? "" }

    // Only a folder of the group can be read by both programs.
    static func file(_ widget: String) -> URL? {
        guard let name = widget.addingPercentEncoding(withAllowedCharacters: .alphanumerics) else { return nil }
        return FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: plist("ZrowGroup"))?.appendingPathComponent("widget-\(name).json")
    }
}
