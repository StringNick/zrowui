// The app's side of live activities and widgets, called by live_ios.m. ActivityKit and WidgetKit are only there for Swift.
import ActivityKit
import Foundation
import UIKit
import WidgetKit

func zrowPressed(_ event: String) async {
    await MainActor.run { ZhLive.event?(event) }
    // The app is asleep again soon after the end of this. Until then it can ask for more time: `HostAsk.BackgroundBegin`.
    try? await Task.sleep(nanoseconds: 1_000_000_000)
}

@objc(ZhLive) public final class ZhLive: NSObject {
    // The numbers of `ZH_ANSWER_*`.
    private static let ok: UInt32 = 0, denied: UInt32 = 1, cancelled: UInt32 = 2, failed: UInt32 = 4
    public typealias Answer = @convention(block) (UInt32, Any?) -> Void

    @objc public static var event: ((String) -> Void)?

    // Those the person swiped away. They stay away until the app ends them, also after it was started again.
    private static let awayKey = "zrowui.live.away"
    private static var away: Set<String> {
        get { Set(UserDefaults.standard.stringArray(forKey: awayKey) ?? []) }
        set { UserDefaults.standard.set(Array(newValue), forKey: awayKey) }
    }
    private static var watched: Set<String> = []

    private static func running(_ id: String) -> Activity<ZrowLive>? {
        Activity<ZrowLive>.activities.first { $0.attributes.id == id && ($0.activityState == .active || $0.activityState == .stale) }
    }

    private static func watch(_ a: Activity<ZrowLive>) {
        guard watched.insert(a.id).inserted else { return }
        Task { @MainActor in
            defer {
                watched.remove(a.id)
                ending.remove(a.id)
            }
            for await state in a.activityStateUpdates {
                // One that the app ended itself is dismissed too, but it is not there any more by then.
                if state == .dismissed && !ending.contains(a.id) { away.insert(a.attributes.id) }
                if state == .dismissed || state == .ended { break }
            }
        }
    }
    private static var ending: Set<String> = []

    @objc public static func start() {
        for a in Activity<ZrowLive>.activities {
            // Put away while the app did not run.
            if a.activityState == .dismissed { away.insert(a.attributes.id) } else { watch(a) }
        }
    }

    private static func read<T: Decodable>(_ type: T.Type, _ value: Any?) throws -> T {
        let obj = value ?? [:]
        guard JSONSerialization.isValidJSONObject(obj) else {
            throw NSError(domain: "ZrowLive", code: -1, userInfo: [NSLocalizedDescriptionKey: "invalid JSON payload"])
        }
        return try JSONDecoder().decode(type, from: JSONSerialization.data(withJSONObject: obj))
    }

    @objc public static func show(_ live: NSDictionary, done: @escaping Answer) {
        guard ActivityAuthorizationInfo().areActivitiesEnabled else { done(denied, nil); return }
        guard let id = live["id"] as? String else { done(failed, "no id"); return }
        if away.contains(id) { done(cancelled, nil); return }
        do {
            let state = try read(ZrowLive.ContentState.self, live)
            let after = live["stale_after_s"] as? Double ?? 0
            let content = ActivityContent(state: state, staleDate: after > 0 ? Date(timeIntervalSinceNow: after) : nil)
            if let a = running(id) {
                watch(a)
                let alert = live["alert"] as? Bool ?? false
                    ? AlertConfiguration(title: "\(state.title)", body: "\(state.status)", sound: .default) : nil
                Task { await a.update(content, alertConfiguration: alert); done(ok, nil) }
                return
            }
            watch(try Activity.request(attributes: ZrowLive(id: id), content: content, pushType: nil))
            done(ok, nil)
        } catch {
            done(failed, "\(error.localizedDescription) (\(error))")
        }
    }

    @objc public static func end(_ id: String, keep: Double, done: @escaping Answer) {
        away.remove(id)
        let all = Activity<ZrowLive>.activities.filter { $0.attributes.id == id }
        for a in all { ending.insert(a.id) }
        Task {
            for a in all {
                // Its buttons would lead nowhere.
                var state = a.content.state
                state.actions = []
                await a.end(ActivityContent(state: state, staleDate: nil), dismissalPolicy: keep > 0 ? .after(Date(timeIntervalSinceNow: keep)) : .immediate)
            }
            done(ok, nil)
        }
    }

    @objc public static func widget(_ card: NSDictionary, done: @escaping Answer) {
        guard let id = card["id"] as? String, (Bundle.main.object(forInfoDictionaryKey: "ZrowWidgets") as? [String] ?? []).contains(id) else {
            done(ok, "Missing")
            return
        }
        guard let file = ZrowShared.file(id) else { done(failed, "the app has no group \(ZrowShared.plist("ZrowGroup")): sign it with that entitlement"); return }
        guard JSONSerialization.isValidJSONObject(card) else {
            done(failed, "invalid widget JSON payload")
            return
        }
        do {
            let data = try JSONSerialization.data(withJSONObject: card, options: .sortedKeys)
            // The system shows an app only so many times a day what is new in its widget.
            if (try? Data(contentsOf: file)) == data { done(ok, nil); return }
            try data.write(to: file, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
            WidgetCenter.shared.reloadTimelines(ofKind: id)
            done(ok, nil)
        } catch {
            done(failed, error.localizedDescription)
        }
    }
}
