// The looks of a live activity and of a widget. The app fills them in; it has no code here. No words stand in this file: all that can be read comes from
// the app or from the system.
import ActivityKit
import AppIntents
import SwiftUI
import WidgetKit

extension ZrowState {
    var symbol: String {
        switch self {
        case .busy: return "ellipsis.circle.fill"
        case .asks: return "questionmark.circle.fill"
        case .done: return "checkmark.circle.fill"
        case .failed: return "xmark.circle.fill"
        case .paused: return "pause.circle.fill"
        }
    }
    var color: Color {
        switch self {
        case .busy: return zrowTint
        case .asks: return .orange
        case .done: return .green
        case .failed: return .red
        case .paused: return .secondary
        }
    }
    // The clock of what is over does not run on.
    var runs: Bool { self == .busy || self == .asks }
}

let zrowTint: Color = {
    let hex = ZrowShared.plist("ZrowTint").dropFirst()
    guard hex.count == 6, let v = UInt32(hex, radix: 16) else { return .blue }
    return Color(red: Double(v >> 16 & 255) / 255, green: Double(v >> 8 & 255) / 255, blue: Double(v & 255) / 255)
}()

struct ZrowMark: View {
    let state: ZrowState
    var body: some View { Image(systemName: state.symbol).symbolRenderingMode(.hierarchical).foregroundStyle(state.color).accessibilityHidden(true) }
}

struct ZrowClock: View {
    let state: ZrowState
    let since_ms: Double
    var body: some View {
        if since_ms > 0 {
            let start = Date(timeIntervalSince1970: since_ms / 1000)
            Group {
                if state.runs { Text(timerInterval: start...start.addingTimeInterval(86400), countsDown: false) } else { Text(start, style: .relative) }
            }
            .monospacedDigit().multilineTextAlignment(.trailing).lineLimit(1).foregroundStyle(.secondary)
        }
    }
}

struct ZrowButtons: View {
    let actions: [ZrowAction]
    let small: Bool
    var height: CGFloat = 5
    let event: (ZrowAction) -> String

    private func label(_ a: ZrowAction) -> some View {
        Text(a.title).font(small ? .caption.weight(.semibold) : .subheadline.weight(.semibold)).lineLimit(1).minimumScaleFactor(0.8)
            .frame(maxWidth: small ? nil : .infinity).padding(.horizontal, small ? 10 : 12).padding(.vertical, height)
            .foregroundStyle(a.destructive ? AnyShapeStyle(.red) : AnyShapeStyle(.white))
            .background(a.destructive ? AnyShapeStyle(.quaternary) : AnyShapeStyle(zrowTint), in: Capsule())
    }

    var body: some View {
        HStack(spacing: small ? 6 : 10) {
            ForEach(actions.prefix(2), id: \.id) { a in
                if a.guarded { Button(intent: ZrowGuardedPress(event(a))) { label(a) } } else { Button(intent: ZrowPress(event(a))) { label(a) } }
            }
        }
        .buttonStyle(.plain)
    }
}

// ---- A live activity ----

struct ZrowLiveFoot: View {
    let id: String
    let s: ZrowLive.ContentState
    var tight = false
    var body: some View {
        VStack(alignment: .leading, spacing: tight ? 7 : 10) {
            if !s.detail.isEmpty { Text(s.detail).font(.footnote).foregroundStyle(.secondary).lineLimit(tight ? 1 : 2).frame(maxWidth: .infinity, alignment: .leading) }
            if let p = s.progress { ProgressView(value: min(max(p, 0), 1)).tint(s.state.color) }
            if !s.actions.isEmpty {
                ZrowButtons(actions: s.actions, small: false, height: tight ? 6 : 9) { ZrowEvent.json("Live", ["id": id, "action": $0.id, "place": s.place]) }
            }
        }
    }
}

struct ZrowLiveCard: View {
    let id: String
    let s: ZrowLive.ContentState
    let stale: Bool
    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 10) {
                ZrowMark(state: s.state).font(.title2)
                VStack(alignment: .leading, spacing: 1) {
                    Text(s.title).font(.headline).lineLimit(1)
                    Text(s.status).font(.subheadline).foregroundStyle(.secondary).lineLimit(1)
                }
                Spacer(minLength: 8)
                ZrowClock(state: s.state, since_ms: s.since_ms).font(.subheadline).frame(maxWidth: 76, alignment: .trailing)
            }
            ZrowLiveFoot(id: id, s: s)
        }
        .padding(16)
        .opacity(stale ? 0.55 : 1)
    }
}

struct ZrowLiveWidget: Widget {
    var body: some WidgetConfiguration {
        ActivityConfiguration(for: ZrowLive.self) { c in
            ZrowLiveCard(id: c.attributes.id, s: c.state, stale: c.isStale)
                .widgetURL(ZrowEvent.url(ZrowEvent.json("Live", ["id": c.attributes.id, "action": "", "place": c.state.place])))
        } dynamicIsland: { c in
            DynamicIsland {
                DynamicIslandExpandedRegion(.leading) { ZrowMark(state: c.state.state).font(.title2).padding(.leading, 6) }
                DynamicIslandExpandedRegion(.trailing) {
                    ZrowClock(state: c.state.state, since_ms: c.state.since_ms).font(.subheadline).frame(width: 72, alignment: .trailing).padding(.trailing, 6)
                }
                // The system cuts off what is higher than 160 points, the row beside the camera among them.
                DynamicIslandExpandedRegion(.bottom) {
                    VStack(alignment: .leading, spacing: 7) {
                        VStack(alignment: .leading, spacing: 0) {
                            Text(c.state.title).font(.subheadline.weight(.semibold)).lineLimit(1)
                            Text(c.state.status).font(.footnote).foregroundStyle(.secondary).lineLimit(1)
                        }
                        ZrowLiveFoot(id: c.attributes.id, s: c.state, tight: true)
                    }
                    .padding(.horizontal, 6)
                }
            } compactLeading: {
                ZrowMark(state: c.state.state)
            } compactTrailing: {
                if let p = c.state.progress, c.state.state != .asks {
                    ProgressView(value: min(max(p, 0), 1)).progressViewStyle(.circular).tint(c.state.state.color).frame(width: 18, height: 18)
                } else if c.state.since_ms > 0 && c.state.state.runs {
                    ZrowClock(state: c.state.state, since_ms: c.state.since_ms).font(.caption).minimumScaleFactor(0.7).frame(width: 44)
                } else {
                    ZrowMark(state: c.state.state)
                }
            } minimal: {
                ZrowMark(state: c.state.state)
            }
            .widgetURL(ZrowEvent.url(ZrowEvent.json("Live", ["id": c.attributes.id, "action": "", "place": c.state.place])))
            .keylineTint(c.state.state.color)
        }
    }
}

// ---- A widget ----

struct ZrowEntry: TimelineEntry {
    let date: Date
    let card: ZrowCard
}

struct ZrowProvider: TimelineProvider {
    let id, title, about: String

    private func now() -> ZrowEntry {
        // Until the app has said something it shows what it is for.
        let card = ZrowShared.file(id).flatMap { try? Data(contentsOf: $0) }.flatMap { try? JSONDecoder().decode(ZrowCard.self, from: $0) }
        return ZrowEntry(date: Date(), card: card ?? ZrowCard(id: id, title: title, value: "", note: about, rows: [], place: ""))
    }
    func placeholder(in context: Context) -> ZrowEntry { now() }
    func getSnapshot(in context: Context, completion: @escaping (ZrowEntry) -> Void) { completion(now()) }
    // Nothing changes in it by itself: the app says when.
    func getTimeline(in context: Context, completion: @escaping (Timeline<ZrowEntry>) -> Void) { completion(Timeline(entries: [now()], policy: .never)) }
}

func zrowPlace(_ card: ZrowCard, _ row: String, _ place: String) -> URL {
    ZrowEvent.url(ZrowEvent.json("Widget", ["id": card.id, "row": row, "action": "", "place": place]))
}

struct ZrowRowView: View {
    let card: ZrowCard
    let row: ZrowRow
    var body: some View {
        HStack(spacing: 8) {
            Link(destination: zrowPlace(card, row.id, row.place)) {
                HStack(spacing: 8) {
                    ZrowMark(state: row.state).font(.body)
                    VStack(alignment: .leading, spacing: 0) {
                        Text(row.title).font(.footnote.weight(.semibold)).lineLimit(1)
                        if !row.detail.isEmpty { Text(row.detail).font(.caption2).foregroundStyle(.secondary).lineLimit(1) }
                    }
                    Spacer(minLength: 0)
                }
            }
            if row.actions.isEmpty {
                ZrowClock(state: row.state, since_ms: row.since_ms).font(.caption2).frame(maxWidth: 58, alignment: .trailing)
            } else {
                ZrowButtons(actions: row.actions, small: true) { ZrowEvent.json("Widget", ["id": card.id, "row": row.id, "action": $0.id, "place": row.place]) }.fixedSize()
            }
        }
    }
}

struct ZrowWidgetView: View {
    @Environment(\.widgetFamily) private var family
    let card: ZrowCard

    var body: some View {
        content.containerBackground(.background, for: .widget).widgetURL(zrowPlace(card, "", card.place))
    }

    @ViewBuilder private var content: some View {
        switch family {
        case .accessoryInline:
            Text(card.value.isEmpty ? card.title : "\(card.value) \(card.title)")
        case .accessoryCircular:
            ZStack {
                AccessoryWidgetBackground()
                if card.value.isEmpty { Image(systemName: (card.rows.first?.state ?? .done).symbol).font(.title2) } else { Text(card.value).font(.title2.weight(.semibold)).minimumScaleFactor(0.5).padding(6) }
            }
        case .accessoryRectangular:
            VStack(alignment: .leading, spacing: 1) {
                Text(card.value.isEmpty ? card.title : "\(card.value) \(card.title)").font(.headline).lineLimit(1).widgetAccentable()
                if let r = card.rows.first { Text(r.title).lineLimit(1); Text(r.detail).foregroundStyle(.secondary).lineLimit(1) } else { Text(card.note).foregroundStyle(.secondary).lineLimit(2) }
            }
            .font(.footnote).frame(maxWidth: .infinity, alignment: .leading)
        case .systemSmall:
            VStack(alignment: .leading, spacing: 4) {
                Text(card.title).font(.footnote.weight(.semibold)).foregroundStyle(.secondary).lineLimit(1)
                if !card.value.isEmpty { Text(card.value).font(.system(size: 40, weight: .semibold, design: .rounded)).lineLimit(1).minimumScaleFactor(0.5).widgetAccentable() }
                Spacer(minLength: 0)
                if let r = card.rows.first {
                    HStack(alignment: .firstTextBaseline, spacing: 5) {
                        ZrowMark(state: r.state).font(.footnote)
                        Text(r.title).font(.footnote).lineLimit(2)
                    }
                } else {
                    Text(card.note).font(.footnote).foregroundStyle(.secondary).lineLimit(3)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        default:
            VStack(alignment: .leading, spacing: 9) {
                HStack {
                    Text(card.title).font(.footnote.weight(.semibold)).foregroundStyle(.secondary).lineLimit(1)
                    Spacer()
                    Text(card.value).font(.footnote.weight(.semibold)).monospacedDigit().foregroundStyle(.secondary)
                }
                if card.rows.isEmpty { Text(card.note).font(.subheadline).foregroundStyle(.secondary) }
                ForEach(card.rows.prefix(family == .systemMedium ? 3 : 7), id: \.id) { ZrowRowView(card: card, row: $0) }
                Spacer(minLength: 0)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        }
    }
}

func zrowWidget(_ id: String, _ title: String, _ about: String, _ families: [WidgetFamily]) -> some WidgetConfiguration {
    StaticConfiguration(kind: id, provider: ZrowProvider(id: id, title: title, about: about)) { ZrowWidgetView(card: $0.card) }
        .configurationDisplayName(Text(verbatim: title)).description(Text(verbatim: about)).supportedFamilies(families)
}
