// The address book: the picker and the editor of the system, which need no permission, and a search in what the person lets the app read.
#import "zh_ios.h"

#if !ZH_USE_CONTACTS
uint64_t zh_ios_contacts_caps(void) { return 0; }
bool zh_ios_contacts(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
#else
#import <CommonCrypto/CommonDigest.h>
#import <ContactsUI/ContactsUI.h>

UIViewController *zh_ios_front(void);

uint64_t zh_ios_contacts_caps(void) { return ZH_CAN_CONTACTS; }

NSString *zh_ios_contacts_state(void) {
    CNAuthorizationStatus s = [CNContactStore authorizationStatusForEntityType:CNEntityTypeContacts];
    if (@available(iOS 18.0, *)) if (s == CNAuthorizationStatusLimited) return @"Limited";
    switch (s) {
        case CNAuthorizationStatusNotDetermined: return @"Unasked";
        case CNAuthorizationStatusRestricted: return @"Forbidden";
        case CNAuthorizationStatusAuthorized: return @"Allowed";
        default: return @"Blocked";
    }
}

void zh_ios_contacts_question(dispatch_block_t then) {
    [[CNContactStore new] requestAccessForEntityType:CNEntityTypeContacts completionHandler:^(BOOL ok, NSError *e) { (void)ok; (void)e; then(); }];
}

// One after the other, beside the main thread: an address book may have ten thousand people.
static dispatch_queue_t desk(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = dispatch_queue_create("zrowui.contacts", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0)); });
    return q;
}

// ---- Pictures ----

static NSURL *pictures(void) {
    return [[NSFileManager.defaultManager URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask].firstObject URLByAppendingPathComponent:@"contacts" isDirectory:YES];
}

// Named by what is in it: the same picture is written once, and a new one has another path.
static NSString *keep_picture(NSData *d) {
    if (!d.length) return @"";
    unsigned char sum[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(d.bytes, (CC_LONG)d.length, sum);
    NSMutableString *name = [NSMutableString string];
    for (int i = 0; i < 16; i++) [name appendFormat:@"%02x", sum[i]];
    NSURL *to = [pictures() URLByAppendingPathComponent:name];
    // The date says when it was last given out.
    if ([to setResourceValue:NSDate.date forKey:NSURLContentModificationDateKey error:NULL]) return to.path;
    [NSFileManager.defaultManager createDirectoryAtURL:pictures() withIntermediateDirectories:YES attributes:nil error:NULL];
    return [d writeToURL:to atomically:YES] ? to.path : @"";
}

static void drop_old_pictures(void) {
    NSFileManager *fm = NSFileManager.defaultManager;
    for (NSURL *u in [fm contentsOfDirectoryAtURL:pictures() includingPropertiesForKeys:@[ NSURLContentModificationDateKey ] options:0 error:NULL]) {
        NSDate *at = nil;
        [u getResourceValue:&at forKey:NSURLContentModificationDateKey error:NULL];
        if (at && -at.timeIntervalSinceNow > 24 * 3600) [fm removeItemAtURL:u error:NULL];
    }
}

// ---- A person as a `Contact` ----

static NSString *name_of(CNContact *c) {
    NSString *n = [CNContactFormatter stringFromContact:c style:CNContactFormatterStyleFullName];
    if (n.length) return n;
    if (c.organizationName.length) return c.organizationName;
    return c.phoneNumbers.firstObject.value.stringValue ?: c.emailAddresses.firstObject.value ?: @"";
}

static NSDictionary *labeled(NSString *label, NSString *value) {
    return @{ @"label" : label.length ? [CNLabeledValue localizedStringForLabel:label] : @"", @"value" : value ?: @"" };
}

static NSDictionary *contact_of(CNContact *c, NSData *picture) {
    NSMutableArray *phones = [NSMutableArray array], *emails = [NSMutableArray array];
    for (CNLabeledValue<CNPhoneNumber *> *p in c.phoneNumbers) [phones addObject:labeled(p.label, p.value.stringValue)];
    for (CNLabeledValue<NSString *> *m in c.emailAddresses) [emails addObject:labeled(m.label, m.value)];
    return @{ @"id" : c.identifier, @"name" : name_of(c), @"given" : c.givenName, @"family" : c.familyName, @"company" : c.organizationName,
              @"phones" : phones, @"emails" : emails, @"picture" : keep_picture(picture) };
}

// ---- Search ----

static NSString *plain(NSString *s) {
    return [s stringByFoldingWithOptions:NSCaseInsensitiveSearch | NSDiacriticInsensitiveSearch | NSWidthInsensitiveSearch locale:nil];
}

static NSString *digits(NSString *s) {
    NSMutableString *out = [NSMutableString string];
    for (NSUInteger i = 0; i < s.length; i++) {
        unichar c = [s characterAtIndex:i];
        // Latin, Arabic, Persian.
        for (int k = 0; k < 3; k++) {
            unichar zero = (unichar[]){'0', 0x660, 0x6F0}[k];
            if (c >= zero && c <= zero + 9) [out appendFormat:@"%d", c - zero];
        }
    }
    return out;
}

// Without the zeros that stand for a country or a town.
static NSString *bare(NSString *digits) {
    NSUInteger i = 0;
    while (i < digits.length && [digits characterAtIndex:i] == '0') i++;
    return [digits substringFromIndex:i];
}

// The same number, or a part of it. Written with and without the code of the country, a number has the same end.
static bool same_number(NSString *asked, NSString *has) {
    if ([has containsString:asked]) return true;
    NSString *a = bare(asked), *h = bare(has);
    if (a.length >= 3 && [h containsString:a]) return true;
    if (h.length >= 7 && [a hasSuffix:h]) return true;
    return a.length >= 10 && h.length >= 10 && [[a substringFromIndex:a.length - 10] isEqualToString:[h substringFromIndex:h.length - 10]];
}

// What a search looks at.
@interface ZhKnown : NSObject
@property (nonatomic) NSString *key, *name;
@property (nonatomic) NSArray<NSString *> *emails, *numbers;
@end

@implementation ZhKnown
- (instancetype)initWith:(CNContact *)c {
    if (!(self = [super init])) return nil;
    self.key = c.identifier;
    self.name = plain(name_of(c));
    NSMutableArray *m = [NSMutableArray array], *n = [NSMutableArray array];
    for (CNLabeledValue<NSString *> *e in c.emailAddresses) [m addObject:plain(e.value)];
    for (CNLabeledValue<CNPhoneNumber *> *p in c.phoneNumbers) [n addObject:digits(p.value.stringValue)];
    self.emails = m;
    self.numbers = n;
    return self;
}
@end

@interface ZhLook : NSObject
@property (nonatomic) NSString *text, *number;
@property (nonatomic) NSArray<NSString *> *words;
@end

@implementation ZhLook
- (instancetype)initWith:(NSString *)text {
    if (!(self = [super init])) return nil;
    self.text = plain([text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
    NSMutableArray *w = [NSMutableArray array];
    for (NSString *s in [self.text componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]) if (s.length) [w addObject:s];
    self.words = w;
    bool letters = [self.text rangeOfCharacterFromSet:NSCharacterSet.letterCharacterSet].length > 0;
    self.number = letters ? @"" : digits(self.text);
    return self;
}
- (bool)finds:(ZhKnown *)k {
    bool all = true;
    for (NSString *w in self.words) if (![k.name containsString:w]) { all = false; break; }
    if (all) return true;
    for (NSString *m in k.emails) if ([m containsString:self.text]) return true;
    if (self.number.length) for (NSString *n in k.numbers) if (same_number(self.number, n)) return true;
    return false;
}
@end

static NSArray *keys(void) {
    return @[ [CNContactFormatter descriptorForRequiredKeysForStyle:CNContactFormatterStyleFullName], CNContactOrganizationNameKey, CNContactPhoneNumbersKey, CNContactEmailAddressesKey ];
}

// Grows with each change of the address book.
static _Atomic uint64_t g_change;

// Everybody, in the order of the system. To read ten thousand people takes seconds, so they are read again only after a change. On the desk.
static NSArray<ZhKnown *> *everybody(CNContactStore *store, NSError **e) {
    static NSArray<ZhKnown *> *known;
    static uint64_t since;
    uint64_t now = g_change;
    if (known && since == now) return known;
    CNContactFetchRequest *r = [[CNContactFetchRequest alloc] initWithKeysToFetch:keys()];
    r.sortOrder = CNContactSortOrderUserDefault;
    NSMutableArray<ZhKnown *> *all = [NSMutableArray array];
    if (![store enumerateContactsWithFetchRequest:r error:e usingBlock:^(CNContact *c, BOOL *stop) { (void)stop; [all addObject:[[ZhKnown alloc] initWith:c]]; }]) return nil;
    since = now;
    return known = all;
}

static void find(NSString *text, NSUInteger limit, zh_answer done) {
    CNContactStore *store = [CNContactStore new];
    NSError *e = nil;
    NSArray<ZhKnown *> *all = everybody(store, &e);
    ZhLook *look = [[ZhLook alloc] initWith:text];
    NSMutableArray<NSString *> *ids = [NSMutableArray array];
    for (ZhKnown *k in all) {
        if (ids.count >= limit) break;
        if ([look finds:k]) [ids addObject:k.key];
    }
    NSArray<CNContact *> *found = !all ? nil : !ids.count ? @[] : [store unifiedContactsMatchingPredicate:[CNContact predicateForContactsWithIdentifiers:ids]
        keysToFetch:[keys() arrayByAddingObjectsFromArray:@[ CNContactGivenNameKey, CNContactFamilyNameKey, CNContactThumbnailImageDataKey ]] error:&e];
    if (!found) { done(ZH_ANSWER_FAILED, e.localizedDescription ?: @"the address book cannot be read"); return; }
    // They come in an order of their own.
    NSMutableDictionary<NSString *, CNContact *> *by = [NSMutableDictionary dictionary];
    for (CNContact *c in found) by[c.identifier] = c;
    drop_old_pictures();
    NSMutableArray *out = [NSMutableArray array];
    for (NSString *k in ids) if (by[k]) [out addObject:contact_of(by[k], by[k].thumbnailImageData)];
    done(ZH_ANSWER_OK, @{ @"Contacts" : @{ @"contacts" : out } });
}

// ---- Changes ----

// Main thread. A sync changes many people one after the other: the app hears of it when it has been quiet for a moment.
static void watch(void) {
    static bool on;
    if (on) return;
    on = true;
    [NSNotificationCenter.defaultCenter addObserverForName:CNContactStoreDidChangeNotification object:nil queue:nil usingBlock:^(NSNotification *n) {
        (void)n;
        uint64_t mine = ++g_change;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 2), dispatch_get_main_queue(), ^{
            if (mine == g_change) zh_push_system("\"ContactsChanged\"", 17);
        });
    }];
}

// ---- The screens of the system ----

// It holds the ask while one of them is open; one at a time. Main thread.
@interface ZhPeople : NSObject <CNContactPickerDelegate, CNContactViewControllerDelegate>
@property (nonatomic, copy) zh_answer done;
@end

// The picker lets choose many when its delegate has the method for it.
@interface ZhManyPeople : ZhPeople
@end

static ZhPeople *g_people;

@implementation ZhPeople
// Whoever gets the ask from here answers it.
- (zh_answer)leave {
    zh_answer done = self.done;
    self.done = nil;
    if (g_people == self) g_people = nil;
    return done;
}
- (void)end:(uint32_t)status {
    zh_answer done = [self leave];
    if (done) done(status, nil);
}
- (void)take:(NSArray<CNContact *> *)all {
    if (!all.count) { [self end:ZH_ANSWER_CANCELLED]; return; }
    zh_answer done = [self leave];
    if (!done) return;
    dispatch_async(desk(), ^{
        drop_old_pictures();
        NSMutableArray *out = [NSMutableArray array];
        for (CNContact *c in all) [out addObject:contact_of(c, c.thumbnailImageData)];
        done(ZH_ANSWER_OK, @{ @"Contacts" : @{ @"contacts" : out } });
    });
}
- (void)contactPickerDidCancel:(CNContactPickerViewController *)p { (void)p; [self end:ZH_ANSWER_CANCELLED]; }
- (void)contactPicker:(CNContactPickerViewController *)p didSelectContact:(CNContact *)c { (void)p; [self take:@[ c ]]; }
- (void)contactViewController:(CNContactViewController *)v didCompleteWithContact:(CNContact *)c {
    [v.navigationController dismissViewControllerAnimated:YES completion:nil];
    [self end:c ? ZH_ANSWER_OK : ZH_ANSWER_CANCELLED];
}
@end

@implementation ZhManyPeople
- (void)contactPicker:(CNContactPickerViewController *)p didSelectContacts:(NSArray<CNContact *> *)all { (void)p; [self take:all]; }
@end

static void show(UIViewController *v, ZhPeople *who, zh_answer done) {
    UIViewController *front = zh_ios_front();
    if (g_people || !front) { done(ZH_ANSWER_FAILED, g_people ? @"a screen of the address book is open" : @"there is no window"); return; }
    who.done = done;
    g_people = who;
    // Without this a swipe down would leave the ask without an answer.
    v.modalInPresentation = YES;
    [front presentViewController:v animated:YES completion:nil];
}

static NSString *label_of(NSString *said, NSArray<NSString *> *known) {
    for (NSString *k in known) {
        // `_$!<Mobile>!$_`: the word is in it.
        if ([k localizedCaseInsensitiveContainsString:[NSString stringWithFormat:@"<%@>", said]] || [k caseInsensitiveCompare:said] == NSOrderedSame
            || [[CNLabeledValue localizedStringForLabel:k] caseInsensitiveCompare:said] == NSOrderedSame) return k;
    }
    return said.length ? said : nil;
}

static void add(NSDictionary *a, NSData *picture, zh_answer done) {
    CNMutableContact *c = [CNMutableContact new];
    c.givenName = a[@"given"];
    c.familyName = a[@"family"];
    c.organizationName = a[@"company"];
    if (!c.givenName.length && !c.familyName.length && [a[@"name"] length]) {
        NSPersonNameComponents *n = [[NSPersonNameComponentsFormatter new] personNameComponentsFromString:a[@"name"]];
        c.givenName = n.givenName ?: a[@"name"];
        c.middleName = n.middleName ?: @"";
        c.familyName = n.familyName ?: @"";
    }
    NSArray *usual = @[ CNLabelHome, CNLabelWork, CNLabelOther ];
    NSArray *lines = [usual arrayByAddingObjectsFromArray:@[ CNLabelPhoneNumberMobile, CNLabelPhoneNumberiPhone, CNLabelPhoneNumberMain, CNLabelPhoneNumberHomeFax, CNLabelPhoneNumberWorkFax ]];
    NSMutableArray *phones = [NSMutableArray array], *emails = [NSMutableArray array];
    for (NSDictionary *p in a[@"phones"]) [phones addObject:[CNLabeledValue labeledValueWithLabel:label_of(p[@"label"], lines) value:[CNPhoneNumber phoneNumberWithStringValue:p[@"value"]]]];
    for (NSDictionary *m in a[@"emails"]) [emails addObject:[CNLabeledValue labeledValueWithLabel:label_of(m[@"label"], usual) value:m[@"value"]]];
    c.phoneNumbers = phones;
    c.emailAddresses = emails;
    c.imageData = picture;
    CNContactViewController *v = [CNContactViewController viewControllerForNewContact:c];
    v.contactStore = [CNContactStore new];
    ZhPeople *who = [ZhPeople new];
    v.delegate = who;
    show([[UINavigationController alloc] initWithRootViewController:v], who, done);
}

bool zh_ios_contacts(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"PickContact"]) {
        CNContactPickerViewController *v = [CNContactPickerViewController new];
        ZhPeople *who = [a[@"many"] boolValue] ? [ZhManyPeople new] : [ZhPeople new];
        v.delegate = who;
        show(v, who, done);
        return true;
    }
    if ([op isEqualToString:@"FindContacts"]) {
        NSString *text = a[@"text"];
        NSUInteger limit = [a[@"limit"] unsignedIntegerValue];
        zh_apple_when(@"Contacts", done, ^{
            watch();
            dispatch_async(desk(), ^{ find(text, limit, done); });
        });
        return true;
    }
    if ([op isEqualToString:@"AddContact"]) {
        NSDictionary *c = a[@"contact"];
        dispatch_async(desk(), ^{
            NSData *picture = [c[@"picture"] length] ? [NSData dataWithContentsOfFile:c[@"picture"]] : nil;
            if (![UIImage imageWithData:picture]) picture = nil;
            dispatch_async(dispatch_get_main_queue(), ^{ add(c, picture, done); });
        });
        return true;
    }
    return false;
}
#endif
