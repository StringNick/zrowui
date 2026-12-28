// The calendar: the editor of the system, which needs no permission, and reading and changing it, which does.
#import "zh_ios.h"

#if !ZH_USE_CALENDAR
uint64_t zh_ios_calendar_caps(void) { return 0; }
bool zh_ios_calendar(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
#else
#import <EventKit/EventKit.h>
#import <EventKitUI/EventKitUI.h>
UIViewController *zh_ios_front(void);

uint64_t zh_ios_calendar_caps(void) { return ZH_CAN_CALENDAR; }

// All that reads or writes runs here, one after the other. The names below it are only touched here.
static dispatch_queue_t side(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = dispatch_queue_create("zrowui.calendar", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0)); });
    return q;
}

static EKEventStore *store(void) {
    static EKEventStore *s;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ s = [EKEventStore new]; });
    return s;
}

// ---- The permission ----

NSString *zh_ios_calendar_state(void) {
    EKAuthorizationStatus s = [EKEventStore authorizationStatusForEntityType:EKEntityTypeEvent];
    if (@available(iOS 17, *)) if (s == EKAuthorizationStatusWriteOnly) return @"Limited";
    switch (s) {
        case EKAuthorizationStatusNotDetermined: return @"Unasked";
        case EKAuthorizationStatusRestricted: return @"Forbidden";
        case EKAuthorizationStatusDenied: return @"Blocked";
        default: return @"Allowed";
    }
}

void zh_ios_calendar_question(dispatch_block_t then) {
    EKEventStoreRequestAccessCompletionHandler end = ^(BOOL ok, NSError *e) { (void)ok; (void)e; then(); };
    if (@available(iOS 17, *)) { [store() requestFullAccessToEventsWithCompletion:end]; return; }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [store() requestAccessToEntityType:EKEntityTypeEvent completion:end];
#pragma clang diagnostic pop
}

// `whole`: who may only add would read a calendar without events and could not tell.
static void when(bool whole, zh_answer done, dispatch_block_t then) {
    zh_apple_when(@"Calendar", done, ^{
        if (!whole || ![zh_ios_calendar_state() isEqualToString:@"Limited"]) { dispatch_async(side(), then); return; }
        // The system asks once whether the app may have the rest too, and answers by itself after that.
        zh_ios_calendar_question(^{
            if ([zh_ios_calendar_state() isEqualToString:@"Allowed"]) dispatch_async(side(), then);
            else done(ZH_ANSWER_DENIED, nil);
        });
    });
}

// ---- Times ----

static NSDate *date_of(int64_t ms) { return [NSDate dateWithTimeIntervalSince1970:ms / 1000.0]; }
static int64_t ms_of(NSDate *d) { return llround(d.timeIntervalSince1970 * 1000); }

// The begin of the day of `d`, or of one some days later. A day has 23 or 25 hours when the clock is changed.
static NSDate *day_of(NSDate *d, NSInteger later) {
    NSCalendar *c = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
    return [c startOfDayForDate:[c dateByAddingUnit:NSCalendarUnitDay value:later toDate:[c startOfDayForDate:d] options:0]];
}

static int64_t begin_of(EKEvent *e) { return ms_of(e.allDay ? day_of(e.startDate, 0) : e.startDate); }

static int64_t end_of(EKEvent *e) {
    if (!e.allDay) return ms_of(e.endDate);
    // The system ends such a day a second early.
    NSDate *last = [e.endDate compare:e.startDate] == NSOrderedDescending ? [e.endDate dateByAddingTimeInterval:-1] : e.startDate;
    return ms_of(day_of(last, 1));
}

// ---- An event as the app sees it ----

static NSString *const AT = @"#at=";

// The time an event that repeats was to begin, which it keeps when it is moved. A whole day is the same one in every time zone.
static int64_t meant_at(EKEvent *e) {
    if (!e.allDay) return ms_of(e.occurrenceDate);
    NSCalendar *here = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian], *utc = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
    utc.timeZone = [NSTimeZone timeZoneForSecondsFromGMT:0];
    return ms_of([utc dateFromComponents:[here components:NSCalendarUnitYear | NSCalendarUnitMonth | NSCalendarUnitDay fromDate:e.occurrenceDate]]);
}

static NSString *id_of(EKEvent *e) {
    return e.hasRecurrenceRules && !e.isDetached ? [NSString stringWithFormat:@"%@%@%lld", e.eventIdentifier, AT, meant_at(e)] : e.eventIdentifier;
}

// Those at a time or a place, and those after the beginning, have no word in the contract.
static NSNumber *remind_of(EKEvent *e) {
    NSNumber *first = nil;
    for (EKAlarm *a in e.alarms) {
        if (a.absoluteDate || a.structuredLocation || a.relativeOffset > 0) continue;
        NSNumber *min = @(llround(-a.relativeOffset / 60));
        if (!first || [min compare:first] == NSOrderedDescending) first = min;
    }
    return first;
}

static NSDictionary *words(EKEvent *e) {
    return @{ @"id" : id_of(e) ?: @"", @"title" : e.title ?: @"", @"place" : e.location ?: @"", @"notes" : e.notes ?: @"", @"begin_ms" : @(begin_of(e)), @"end_ms" : @(end_of(e)),
              @"all_day" : @(e.allDay), @"remind_min" : remind_of(e) ?: NSNull.null, @"calendar" : e.calendar.title ?: @"",
              @"ahead_min" : @([NSTimeZone.defaultTimeZone secondsFromGMTForDate:e.startDate] / 60) };
}

static void put(EKEvent *e, NSDictionary *a, bool times) {
    e.title = a[@"title"];
    e.location = a[@"place"];
    e.notes = a[@"notes"];
    if (times) {
        NSDate *begin = date_of([a[@"begin_ms"] longLongValue]), *end = date_of([a[@"end_ms"] longLongValue]);
        e.allDay = [a[@"all_day"] boolValue];
        if (e.allDay) {
            begin = day_of(begin, 0);
            NSDate *last = day_of([end dateByAddingTimeInterval:-0.001], 0);
            end = [day_of([last laterDate:begin], 1) dateByAddingTimeInterval:-1];
        }
        e.startDate = begin;
        e.endDate = end;
    }
    NSNumber *remind = a[@"remind_min"] == NSNull.null ? nil : a[@"remind_min"];
    // Untouched when it is the one that is there: the event may have others besides.
    if (remind == remind_of(e) || [remind isEqual:remind_of(e)]) return;
    e.alarms = remind ? @[ [EKAlarm alarmWithRelativeOffset:-60.0 * remind.doubleValue] ] : nil;
}

// ---- Reading ----

// The system looks no further than four years at once and does not say so.
static const int64_t DAY_MS = 86400000, MOST_MS = 1460 * DAY_MS;

static NSArray<EKEvent *> *between(int64_t from, int64_t until) {
    return [store() eventsMatchingPredicate:[store() predicateForEventsWithStartDate:date_of(from) endDate:date_of(until) calendars:nil]] ?: @[];
}

static NSArray<NSDictionary *> *read_events(int64_t from, int64_t until) {
    NSMutableArray *out = [NSMutableArray array];
    for (EKEvent *e in until < from ? @[] : between(from, until)) {
        int64_t b = begin_of(e), n = end_of(e);
        if (b < until && (n > from || b >= from)) [out addObject:words(e)];
    }
    NSSortDescriptor *(^by)(NSString *) = ^(NSString *key) { return [NSSortDescriptor sortDescriptorWithKey:key ascending:YES]; };
    [out sortUsingDescriptors:@[ by(@"begin_ms"), by(@"end_ms"), by(@"id") ]];
    return out;
}

// What the app was told last, nil before it has read anything, and of which time.
static NSArray<NSDictionary *> *g_seen;
static int64_t g_from, g_until;
static bool g_looks;

// The system tells of every change, of the app's own too, and of many that nobody sees. The app hears of those that make its last answer untrue.
static void look(void) {
    g_looks = false;
    NSArray *now = read_events(g_from, g_until);
    if ([now isEqualToArray:g_seen]) return;
    g_seen = now;
    static const char event[] = "\"CalendarChanged\"";
    zh_push_system(event, sizeof event - 1);
}

static void watch(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        [NSNotificationCenter.defaultCenter addObserverForName:EKEventStoreChangedNotification object:store() queue:nil usingBlock:^(NSNotification *n) {
            (void)n;
            dispatch_async(side(), ^{
                if (g_looks) return;
                g_looks = true;
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 500 * NSEC_PER_MSEC), side(), ^{ look(); });
            });
        }];
    });
}

static void read_for(NSDictionary *a, zh_answer done) {
    int64_t from = [a[@"from_ms"] longLongValue], until = [a[@"until_ms"] longLongValue];
    if (until > from && (uint64_t)until - (uint64_t)from > (uint64_t)MOST_MS) { done(ZH_ANSWER_FAILED, @"more than four years at once"); return; }
    watch();
    g_from = from;
    g_until = until;
    g_seen = read_events(from, until);
    done(ZH_ANSWER_OK, @{ @"Events" : @{ @"events" : g_seen } });
}

// ---- Changing ----

static EKEvent *find(NSString *id_, bool *series) {
    *series = false;
    if (!id_.length) return nil;
    NSRange r = [id_ rangeOfString:AT options:NSBackwardsSearch];
    if (r.location == NSNotFound) {
        EKEvent *e = [store() eventWithIdentifier:id_];
        *series = e.hasRecurrenceRules && !e.isDetached;
        return e;
    }
    NSString *base = [id_ substringToIndex:r.location];
    int64_t at = [id_ substringFromIndex:NSMaxRange(r)].longLongValue;
    for (EKEvent *e in between(at - 2 * DAY_MS, at + 2 * DAY_MS)) if (!e.isDetached && [e.eventIdentifier isEqualToString:base] && meant_at(e) == at) return e;
    return nil;
}

static EKCalendar *calendar_named(NSString *name) {
    if (!name.length) return store().defaultCalendarForNewEvents;
    for (EKCalendar *c in [store() calendarsForEntityType:EKEntityTypeEvent]) if (c.allowsContentModifications && [c.title isEqualToString:name]) return c;
    return nil;
}

static void changed(BOOL ok, NSError *e, zh_answer done, id reply) {
    if (g_seen) g_seen = read_events(g_from, g_until);
    // Without an error there was nothing to change.
    if (ok || !e) done(ZH_ANSWER_OK, reply);
    else done(ZH_ANSWER_FAILED, e.localizedDescription);
}

static void save(NSDictionary *a, zh_answer done) {
    bool series = false;
    EKEvent *e;
    if ([a[@"id"] length]) {
        e = find(a[@"id"], &series);
    } else {
        EKCalendar *c = calendar_named(a[@"calendar"]);
        e = c ? [EKEvent eventWithEventStore:store()] : nil;
        e.calendar = c;
    }
    if (!e) { done(ZH_ANSWER_OK, @"Missing"); return; }
    put(e, a, !series);
    NSError *why = nil;
    BOOL ok = [store() saveEvent:e span:series ? EKSpanFutureEvents : EKSpanThisEvent commit:YES error:&why];
    // The same object is kept by the store: without this the next one to read it would see what was not saved.
    if (why) [e reset];
    changed(ok, why, done, @{ @"Text" : @{ @"text" : (series ? e.eventIdentifier : id_of(e)) ?: @"" } });
}

static void delete(NSString *id_, zh_answer done) {
    bool series = false;
    EKEvent *e = find(id_, &series);
    if (!e) { done(ZH_ANSWER_OK, @"Missing"); return; }
    NSError *why = nil;
    BOOL ok = [store() removeEvent:e span:series ? EKSpanFutureEvents : EKSpanThisEvent commit:YES error:&why];
    changed(ok, why, done, nil);
}

// ---- The editor of the system ----

@interface ZhEventEditor : NSObject <EKEventEditViewDelegate>
@property (nonatomic, copy) zh_answer done;
@end

static ZhEventEditor *g_editor;  // the screen does not hold its delegate

@implementation ZhEventEditor
- (void)eventEditViewController:(EKEventEditViewController *)c didCompleteWithAction:(EKEventEditViewAction)action {
    zh_answer done = self.done;
    [c dismissViewControllerAnimated:YES completion:nil];
    g_editor = nil;
    if (done) done(action == EKEventEditViewActionSaved ? ZH_ANSWER_OK : ZH_ANSWER_CANCELLED, nil);
}
@end

static void edit(NSDictionary *a, zh_answer done) {
    if (g_editor) { done(ZH_ANSWER_CANCELLED, nil); return; }
    // One of its own: that of the app belongs to another thread.
    EKEventStore *s = [EKEventStore new];
    EKEvent *e = [EKEvent eventWithEventStore:s];
    put(e, a, true);
    EKEventEditViewController *c = [EKEventEditViewController new];
    c.eventStore = s;
    c.event = e;
    g_editor = [ZhEventEditor new];
    g_editor.done = done;
    c.editViewDelegate = g_editor;
    // Without this a swipe down could leave the ask without an answer.
    c.modalInPresentation = YES;
    [zh_ios_front() presentViewController:c animated:YES completion:nil];
}

bool zh_ios_calendar(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"AddEvent"]) {
        NSDictionary *event = a[@"event"];
        // Since iOS 17 the screen is that of another process, which has the calendar without the app.
        if (@available(iOS 17, *)) edit(event, done);
        else zh_apple_when(@"Calendar", done, ^{ edit(event, done); });
        return true;
    }
    if ([op isEqualToString:@"ReadEvents"]) { when(true, done, ^{ read_for(a, done); }); return true; }
    if ([op isEqualToString:@"SaveEvent"]) {
        NSDictionary *event = a[@"event"];
        when([event[@"id"] length] > 0, done, ^{ save(event, done); });
        return true;
    }
    if ([op isEqualToString:@"DeleteEvent"]) { when(true, done, ^{ delete(a[@"id"], done); }); return true; }
    return false;
}
#endif
