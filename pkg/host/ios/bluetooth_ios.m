// Bluetooth Low Energy, as the one that looks for devices. What states a device has is said in bluetooth.blood.
#import "zh_ios.h"

#if !ZH_USE_BLUETOOTH
uint64_t zh_ios_bluetooth_caps(void) { return 0; }
bool zh_ios_bluetooth(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
#else
#import <CoreBluetooth/CoreBluetooth.h>

// The simulator has no Bluetooth. Started with ZROWUI_TEST_BLUETOOTH=1 it gets made-up devices (bluetooth_test_ios.m) that take the same calls and call back
// in the same way.
#if TARGET_OS_SIMULATOR
bool zh_ios_test_bluetooth(void);
CBManagerAuthorization zh_ios_test_bluetooth_allowed(void);
CBCentralManager *zh_ios_test_bluetooth_manager(id<CBCentralManagerDelegate> d, dispatch_queue_t q);

uint64_t zh_ios_bluetooth_caps(void) { return zh_ios_test_bluetooth() ? ZH_CAN_BLUETOOTH : 0; }
static CBManagerAuthorization allowed(void) { return zh_ios_test_bluetooth_allowed(); }
static CBCentralManager *new_manager(id<CBCentralManagerDelegate> d, dispatch_queue_t q) { return zh_ios_test_bluetooth_manager(d, q); }
#else
uint64_t zh_ios_bluetooth_caps(void) { return ZH_CAN_BLUETOOTH; }
static CBManagerAuthorization allowed(void) { return CBManager.authorization; }
static CBCentralManager *new_manager(id<CBCentralManagerDelegate> d, dispatch_queue_t q) {
    // The app says itself that Bluetooth is off; the window of the system would come at a moment it has not chosen.
    return [[CBCentralManager alloc] initWithDelegate:d queue:q options:@{ CBCentralManagerOptionShowPowerAlertKey : @NO }];
}
#endif

// What the rules of Bluetooth give a device for an answer is 30 seconds; the person may have to confirm a pairing in it.
static const double CONNECT_S = 10, ANSWER_S = 30, LEAVE_S = 3, STATE_S = 10, FOUND_S = 1;
static const int NO_SIGNAL = -127;
static const NSUInteger LONGEST = 512;
static NSString *const OFF = @"Bluetooth is switched off", *const NOT_CONNECTED = @"the device is not connected", *const SILENT = @"the device does not answer";

// Everything below lives on this queue: a busy place calls back hundreds of times in a second.
static dispatch_queue_t radio_queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = dispatch_queue_create("zrowui.bluetooth", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0)); });
    return q;
}
static void after(double s, dispatch_block_t work) { dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(s * NSEC_PER_SEC)), radio_queue(), work); }

// One that a scan found.
@interface ZhSeen : NSObject
@property (nonatomic) CBPeripheral *peer;
@property (nonatomic) NSString *name, *toldName;
@property (nonatomic) NSMutableOrderedSet<NSString *> *services;
@property (nonatomic) NSUInteger toldServices;
@property (nonatomic) int rssi, toldRssi;
@property (nonatomic) CFTimeInterval at;
@end
@implementation ZhSeen
@end

// One thing asked of a device.
@interface ZhBleOp : NSObject
@property (nonatomic) NSString *what;
@property (nonatomic, copy) zh_answer done;  // nil for the list of services that nobody asked for but the next one needs
@property (nonatomic) CBUUID *service, *value;
@property (nonatomic) NSData *bytes;
@property (nonatomic) bool flag;  // `quiet` of a write, `on` of a watch
@end
@implementation ZhBleOp
@end

typedef NS_ENUM(NSInteger, ZhLink) { ZhLinkConnecting, ZhLinkReady, ZhLinkLeaving };

// One connection, from `BleConnect` to `BleLost`. It holds the CBPeripheral: the system lets go of a connection whose object nobody has.
@interface ZhBleDevice : NSObject <CBPeripheralDelegate>
@property (nonatomic, readonly) CBPeripheral *peer;
@property (nonatomic, readonly) ZhLink link;
@property (nonatomic, readonly) NSMutableArray<zh_answer> *connects, *leaves;
@property (nonatomic, readonly) NSMutableArray<ZhBleOp *> *ops;
- (instancetype)initWith:(CBPeripheral *)peer;
- (void)begin;
- (void)connected;
- (void)leave;
- (void)next;
- (void)end:(NSString *)why;
@end

@interface ZhBleWait : NSObject
@property (nonatomic, copy) zh_answer done;
@property (nonatomic, copy) dispatch_block_t then;
@end
@implementation ZhBleWait
@end

@interface ZhRadio : NSObject <CBCentralManagerDelegate>
@property (nonatomic) CBCentralManager *manager;
@property (nonatomic) NSMutableArray<dispatch_block_t> *questions;
@property (nonatomic) NSMutableArray<ZhBleWait *> *waiting;
@property (nonatomic) bool wanted;     // something was asked of it, and not only whether it is allowed
@property (nonatomic) NSNumber *told;  // `BleState`
@property (nonatomic) NSArray<CBUUID *> *scan;  // what it looks for, nil when it does not
@property (nonatomic) bool away;
- (void)wait:(zh_answer)done then:(dispatch_block_t)then;
- (void)look;
@end

static ZhRadio *g_radio;
static NSMutableDictionary<NSString *, ZhSeen *> *g_seen;
static NSMutableDictionary<NSString *, ZhBleDevice *> *g_devices;
// Counts scans and connections asked for and taken back: one that was taken back while the question was open does not begin after it.
static NSUInteger g_clock, g_stopped;
static NSMutableDictionary<NSString *, NSNumber *> *g_left;

static NSString *name_of(CBPeripheral *p) { return p.identifier.UUIDString; }

// Making the manager is what brings up the question, so nobody makes one before something is asked.
static ZhRadio *radio(void) {
    if (g_radio) return g_radio;
    g_seen = [NSMutableDictionary dictionary];
    g_devices = [NSMutableDictionary dictionary];
    g_radio = [ZhRadio new];
    g_radio.manager = new_manager(g_radio, radio_queue());
    return g_radio;
}

// Why a device did not do it.
static NSString *refused(NSError *e) {
    if ([e.domain isEqualToString:CBATTErrorDomain]) {
        switch (e.code) {
            case CBATTErrorReadNotPermitted: return @"this value cannot be read";
            case CBATTErrorWriteNotPermitted: return @"this value cannot be written";
            case CBATTErrorInsufficientAuthentication: case CBATTErrorInsufficientAuthorization: case CBATTErrorInsufficientEncryption: return @"the device wants to be paired first";
            case CBATTErrorInvalidAttributeValueLength: return @"not the length this value has";
        }
        return [NSString stringWithFormat:@"the device refused (%ld)", (long)e.code];
    }
    return e.localizedDescription;
}

static NSString *lost(NSError *e) {
    if ([e.domain isEqualToString:CBErrorDomain]) {
        if (e.code == CBErrorConnectionTimeout) return @"the device is out of reach";
        if (e.code == CBErrorPeripheralDisconnected) return @"the device ended the connection";
    }
    return e.localizedDescription ?: @"the connection ended";
}

@implementation ZhRadio

- (instancetype)init {
    if (!(self = [super init])) return nil;
    _questions = [NSMutableArray array];
    _waiting = [NSMutableArray array];
    NSNotificationCenter *n = NSNotificationCenter.defaultCenter;
    [n addObserver:self selector:@selector(left) name:UIApplicationDidEnterBackgroundNotification object:nil];
    [n addObserver:self selector:@selector(back) name:UIApplicationWillEnterForegroundNotification object:nil];
    // The question of the system lies over the app. The state need not change with a no, so it is looked at again when the question is gone.
    [n addObserver:self selector:@selector(front) name:UIApplicationDidBecomeActiveNotification object:nil];
    return self;
}

- (void)left { dispatch_async(radio_queue(), ^{ self.away = true; if (self.scan) [self.manager stopScan]; }); }
- (void)back { dispatch_async(radio_queue(), ^{ self.away = false; [self search]; }); }
- (void)front { dispatch_async(radio_queue(), ^{ [self look]; }); }

- (void)wait:(zh_answer)done then:(dispatch_block_t)then {
    ZhBleWait *w = [ZhBleWait new];
    w.done = done;
    w.then = then;
    self.wanted = true;
    [self.waiting addObject:w];
    after(STATE_S, ^{
        if (![self.waiting containsObject:w]) return;
        [self.waiting removeObject:w];
        w.done(ZH_ANSWER_FAILED, @"Bluetooth does not answer");
    });
    [self look];
}

- (void)centralManagerDidUpdateState:(CBCentralManager *)c { (void)c; [self look]; }

- (void)look {
    if (allowed() != CBManagerAuthorizationNotDetermined) {
        NSArray<dispatch_block_t> *all = self.questions.copy;
        [self.questions removeAllObjects];
        for (dispatch_block_t q in all) q();
    }
    CBManagerState s = self.manager.state;
    bool on = s == CBManagerStatePoweredOn;
    // The system does not always say that a connection went with it.
    if (!on) for (ZhBleDevice *d in g_devices.allValues) [d end:OFF];
    if (s == CBManagerStateUnknown || s == CBManagerStateResetting) {
        // The objects it has given are worth nothing after this. A scan goes on when it is back.
        if (s == CBManagerStateResetting) [g_seen removeAllObjects];
        return;
    }
    if (self.wanted && (on || s == CBManagerStatePoweredOff) && ![self.told isEqual:@(on)]) {
        self.told = @(on);
        zh_apple_event(@"BleState", @{ @"on" : @(on) });
    }
    if (on) [self search]; else self.scan = nil;
    NSArray<ZhBleWait *> *all = self.waiting.copy;
    [self.waiting removeAllObjects];
    for (ZhBleWait *w in all) {
        if (on) w.then();
        else if (s == CBManagerStateUnauthorized) w.done(ZH_ANSWER_DENIED, nil);
        else if (s == CBManagerStateUnsupported) w.done(ZH_ANSWER_UNAVAILABLE, nil);
        else w.done(ZH_ANSWER_FAILED, OFF);
    }
}

// Begins what `scan` says, also when it runs already. It costs much power and an app that nobody sees has no use for it.
- (void)search {
    if (!self.scan || self.away || self.manager.state != CBManagerStatePoweredOn) return;
    // Else the signal of a device is told once only.
    [self.manager scanForPeripheralsWithServices:self.scan.count ? self.scan : nil options:@{ CBCentralManagerScanOptionAllowDuplicatesKey : @YES }];
}

- (void)centralManager:(CBCentralManager *)c didDiscoverPeripheral:(CBPeripheral *)p advertisementData:(NSDictionary<NSString *, id> *)said RSSI:(NSNumber *)rssi {
    (void)c;
    if (!self.scan) return;
    NSString *peer = name_of(p);
    CFTimeInterval now = CACurrentMediaTime();
    ZhSeen *s = g_seen[peer];
    bool first = !s;
    if (!first && now - s.at < FOUND_S) return;
    if (first) {
        s = g_seen[peer] = [ZhSeen new];
        s.services = [NSMutableOrderedSet orderedSet];
        s.name = @"";
        s.rssi = NO_SIGNAL;
    }
    s.peer = p;
    s.name = said[CBAdvertisementDataLocalNameKey] ?: p.name ?: s.name;
    for (NSString *key in @[ CBAdvertisementDataServiceUUIDsKey, CBAdvertisementDataOverflowServiceUUIDsKey ]) for (CBUUID *u in said[key]) [s.services addObject:u.UUIDString];
    if (rssi.intValue != 127) s.rssi = rssi.intValue;
    if (!first && [s.name isEqual:s.toldName] && s.services.count == s.toldServices && abs(s.rssi - s.toldRssi) < 4) return;
    s.at = now;
    s.toldName = s.name;
    s.toldServices = s.services.count;
    s.toldRssi = s.rssi;
    zh_apple_event(@"BleFound", @{ @"peer" : @{ @"id" : peer, @"name" : s.name, @"rssi" : @(s.rssi), @"services" : s.services.array } });
}

- (void)centralManager:(CBCentralManager *)c didConnectPeripheral:(CBPeripheral *)p {
    ZhBleDevice *d = g_devices[name_of(p)];
    if (d) [d connected];
    else [c cancelPeripheralConnection:p];  // too late, nobody waits for it
}

- (void)centralManager:(CBCentralManager *)c didFailToConnectPeripheral:(CBPeripheral *)p error:(NSError *)e {
    (void)c;
    ZhBleDevice *d = g_devices[name_of(p)];
    if (d.link == ZhLinkConnecting) [d end:lost(e)];
}

- (void)centralManager:(CBCentralManager *)c didDisconnectPeripheral:(CBPeripheral *)p error:(NSError *)e {
    (void)c;
    ZhBleDevice *d = g_devices[name_of(p)];
    // While it connects this is the end of the connection before.
    if (d && d.link != ZhLinkConnecting) [d end:d.link == ZhLinkLeaving ? @"" : lost(e)];
}
@end

@implementation ZhBleDevice {
    ZhBleOp *_now;
    CBCharacteristic *_value;  // that `_now` is about
    NSUInteger _turn;          // a later one takes the time limit of an earlier one away
    NSUInteger _left;          // services whose values are not known yet
    bool _listed;
}

- (instancetype)initWith:(CBPeripheral *)peer {
    if (!(self = [super init])) return nil;
    _peer = peer;
    _connects = [NSMutableArray array];
    _leaves = [NSMutableArray array];
    _ops = [NSMutableArray array];
    return self;
}

- (void)calm { _turn++; }
- (void)within:(double)s else:(dispatch_block_t)late {
    NSUInteger turn = ++_turn;
    CFTimeInterval since = CACurrentMediaTime();
    after(s, ^{
        if (self->_turn != turn) return;
        // The system had the app stopped: what the device said meanwhile comes only now.
        if (CACurrentMediaTime() - since > s + 1) [self within:2 else:late]; else late();
    });
}

- (void)begin {
    g_devices[name_of(_peer)] = self;
    _peer.delegate = self;
    // The system itself would wait for ever.
    [self within:CONNECT_S else:^{ [self end:SILENT]; }];
    [g_radio.manager connectPeripheral:_peer options:nil];
}

- (void)connected {
    if (_link != ZhLinkConnecting) return;
    _link = ZhLinkReady;
    [self calm];
    NSArray<zh_answer> *all = _connects.copy;
    [_connects removeAllObjects];
    for (zh_answer done in all) done(ZH_ANSWER_OK, nil);
}

- (void)leave {
    if (_link == ZhLinkLeaving) return;
    if (_link == ZhLinkConnecting) { [self end:@""]; return; }
    _link = ZhLinkLeaving;
    [g_radio.manager cancelPeripheralConnection:_peer];
    [self within:LEAVE_S else:^{ [self end:@""]; }];
}

// It is over, one way or another; `why` is empty when the app wanted it so.
- (void)end:(NSString *)why {
    ZhLink was = _link;
    [self calm];
    _peer.delegate = nil;
    if (_peer.state != CBPeripheralStateDisconnected && g_radio.manager.state == CBManagerStatePoweredOn) [g_radio.manager cancelPeripheralConnection:_peer];
    [g_devices removeObjectForKey:name_of(_peer)];
    if (_now) [_ops insertObject:_now atIndex:0];
    _now = nil;
    NSArray<ZhBleOp *> *ops = _ops.copy;
    [_ops removeAllObjects];
    for (ZhBleOp *o in ops) if (o.done) o.done(ZH_ANSWER_FAILED, NOT_CONNECTED);
    if (was != ZhLinkConnecting) zh_apple_event(@"BleLost", @{ @"peer" : name_of(_peer), @"why" : why });
    for (zh_answer done in _leaves) done(ZH_ANSWER_OK, nil);
    if (!_connects.count) return;
    if (was == ZhLinkLeaving && g_radio.manager.state == CBManagerStatePoweredOn) {
        ZhBleDevice *again = [[ZhBleDevice alloc] initWith:_peer];
        [again.connects addObjectsFromArray:_connects];
        [again begin];
        return;
    }
    for (zh_answer done in _connects) done(ZH_ANSWER_FAILED, why);
}

// ---- One after the other ----

- (void)next {
    while (_link == ZhLinkReady && !_now && _ops.count) {
        _now = _ops[0];
        if (_now.value && !_listed) {
            _now = [ZhBleOp new];
            _now.what = @"BleServices";
        } else {
            [_ops removeObjectAtIndex:0];
        }
        // After that the device may not be asked anything any more.
        [self within:ANSWER_S else:^{ [self said:self->_now status:ZH_ANSWER_FAILED with:SILENT]; [self end:SILENT]; }];
        [self start:_now];
    }
}

// The one under way is answered; `next` goes on with the others.
- (void)said:(ZhBleOp *)o status:(uint32_t)status with:(id)reply {
    _now = nil;
    _value = nil;
    [self calm];
    if (o.done) o.done(status, reply);
}

- (void)start:(ZhBleOp *)o {
    if (!o.value) { [_peer discoverServices:nil]; return; }
    for (CBService *s in _peer.services) {
        if (![s.UUID isEqual:o.service]) continue;
        for (CBCharacteristic *c in s.characteristics) if (!_value && [c.UUID isEqual:o.value]) _value = c;
    }
    if (!_value) { [self said:o status:ZH_ANSWER_OK with:@"Missing"]; return; }
    CBCharacteristicProperties can = _value.properties;
    if ([o.what isEqualToString:@"BleRead"]) {
        if (can & CBCharacteristicPropertyRead) [_peer readValueForCharacteristic:_value];
        else [self said:o status:ZH_ANSWER_FAILED with:@"this value cannot be read"];
    } else if ([o.what isEqualToString:@"BleWatch"]) {
        if (!(can & (CBCharacteristicPropertyNotify | CBCharacteristicPropertyIndicate))) [self said:o status:ZH_ANSWER_FAILED with:@"this value cannot be watched"];
        else if (_value.isNotifying == o.flag) [self said:o status:ZH_ANSWER_OK with:nil];
        else [_peer setNotifyValue:o.flag forCharacteristic:_value];
    } else {
        CBCharacteristicWriteType type = o.flag ? CBCharacteristicWriteWithoutResponse : CBCharacteristicWriteWithResponse;
        NSUInteger room = [self room:type];
        if (!(can & (o.flag ? CBCharacteristicPropertyWriteWithoutResponse : CBCharacteristicPropertyWrite))) {
            [self said:o status:ZH_ANSWER_FAILED with:@"this value cannot be written so"];
        } else if (o.bytes.length > room) {
            [self said:o status:ZH_ANSWER_FAILED with:[NSString stringWithFormat:@"too long: %lu bytes, at most %lu", (unsigned long)o.bytes.length, (unsigned long)room]];
        } else {
            [_peer writeValue:o.bytes forCharacteristic:_value type:type];
            // Nobody answers a quiet one. It is done when there is room for the next, so there always is when one begins.
            if (o.flag && _peer.canSendWriteWithoutResponse) [self said:o status:ZH_ANSWER_OK with:nil];
        }
    }
}

- (NSUInteger)room:(CBCharacteristicWriteType)type { return MIN([_peer maximumWriteValueLengthForType:type], LONGEST); }

// The device has answered `what`. An answer that came too late is about no one.
- (void)heard:(NSString *)what about:(CBCharacteristic *)c error:(NSError *)e reply:(id)reply {
    if (![_now.what isEqualToString:what] || _value != c) return;
    [self said:_now status:e ? ZH_ANSWER_FAILED : ZH_ANSWER_OK with:e ? refused(e) : reply];
    [self next];
}

- (void)peripheralIsReadyToSendWriteWithoutResponse:(CBPeripheral *)p { (void)p; if (_now.flag) [self heard:@"BleWrite" about:_value error:nil reply:nil]; }
- (void)peripheral:(CBPeripheral *)p didWriteValueForCharacteristic:(CBCharacteristic *)c error:(NSError *)e { (void)p; [self heard:@"BleWrite" about:c error:e reply:nil]; }
- (void)peripheral:(CBPeripheral *)p didUpdateNotificationStateForCharacteristic:(CBCharacteristic *)c error:(NSError *)e { (void)p; [self heard:@"BleWatch" about:c error:e reply:nil]; }

- (void)peripheral:(CBPeripheral *)p didUpdateValueForCharacteristic:(CBCharacteristic *)c error:(NSError *)e {
    NSMutableArray<NSNumber *> *bytes = [NSMutableArray array];
    NSData *now = c.value;
    for (NSUInteger i = 0; i < now.length; i++) [bytes addObject:@(((const uint8_t *)now.bytes)[i])];
    // The system does not say whether this is the answer to a read or a change that is watched. When both could be, the next one is told as the change.
    if ([_now.what isEqualToString:@"BleRead"] && _value == c) { [self heard:@"BleRead" about:c error:e reply:@{ @"Bytes" : @{ @"bytes" : bytes } }]; return; }
    if (e || !c.isNotifying || _link != ZhLinkReady) return;
    zh_apple_event(@"BleValue", @{ @"at" : @{ @"peer" : name_of(p), @"service" : c.service.UUID.UUIDString, @"value" : c.UUID.UUIDString }, @"bytes" : bytes });
}

// ---- What it has: the services first, then the values of each ----

- (void)peripheral:(CBPeripheral *)p didDiscoverServices:(NSError *)e {
    if (![_now.what isEqualToString:@"BleServices"]) return;
    _left = e ? 0 : p.services.count;
    if (_left) for (CBService *s in p.services) [p discoverCharacteristics:nil forService:s];
    else [self listed:e];
}

- (void)peripheral:(CBPeripheral *)p didDiscoverCharacteristicsForService:(CBService *)s error:(NSError *)e {
    (void)p; (void)s; (void)e;  // one that says nothing of its values has none
    if ([_now.what isEqualToString:@"BleServices"] && _left && !--_left) [self listed:nil];
}

- (void)listed:(NSError *)e {
    _listed = !e;
    // Asked for only because the next one needs it.
    if (e && !_now.done && _ops.count) {
        ZhBleOp *o = _ops[0];
        [_ops removeObjectAtIndex:0];
        o.done(ZH_ANSWER_FAILED, refused(e));
    }
    NSMutableArray *all = [NSMutableArray array];
    for (CBService *s in _peer.services) {
        NSMutableArray *values = [NSMutableArray array];
        for (CBCharacteristic *c in s.characteristics) {
            CBCharacteristicProperties can = c.properties;
            [values addObject:@{ @"id" : c.UUID.UUIDString, @"read" : @((bool)(can & CBCharacteristicPropertyRead)), @"write" : @((bool)(can & CBCharacteristicPropertyWrite)),
                                 @"write_quiet" : @((bool)(can & CBCharacteristicPropertyWriteWithoutResponse)),
                                 @"watch" : @((bool)(can & (CBCharacteristicPropertyNotify | CBCharacteristicPropertyIndicate))) }];
        }
        [all addObject:@{ @"id" : s.UUID.UUIDString, @"values" : values }];
    }
    [self heard:@"BleServices" about:nil error:e reply:@{ @"BleServices" : @{ @"services" : all, @"quiet_max" : @([self room:CBCharacteristicWriteWithoutResponse]) } }];
}

- (void)peripheral:(CBPeripheral *)p didModifyServices:(NSArray<CBService *> *)gone {
    (void)gone;
    _listed = false;
    if ([_now.what isEqualToString:@"BleServices"]) [p discoverServices:nil];
}
@end

// ---- What the app asks ----

NSString *zh_ios_bluetooth_state(void) {
    if (!zh_ios_bluetooth_caps()) return @"Unavailable";
    switch (allowed()) {
        case CBManagerAuthorizationNotDetermined: return @"Unasked";
        case CBManagerAuthorizationRestricted: return @"Forbidden";
        case CBManagerAuthorizationDenied: return @"Blocked";
        case CBManagerAuthorizationAllowedAlways: return @"Allowed";
    }
    return @"Blocked";
}

void zh_ios_bluetooth_question(dispatch_block_t then) {
    dispatch_async(radio_queue(), ^{
        [radio().questions addObject:then];
        [g_radio look];
    });
}

// Goes on when the person allows it and Bluetooth is switched on.
static void ready(zh_answer done, dispatch_block_t then) { zh_apple_when(@"Bluetooth", done, ^{ dispatch_async(radio_queue(), ^{ [radio() wait:done then:then]; }); }); }

static void scan(NSArray<NSString *> *services, zh_answer done) {
    NSUInteger mine = ++g_clock;
    ready(done, ^{
        if (g_stopped > mine) { done(ZH_ANSWER_CANCELLED, nil); return; }
        NSMutableArray<CBUUID *> *of = [NSMutableArray array];
        for (NSString *s in services) [of addObject:[CBUUID UUIDWithString:s]];
        if (g_radio.scan) [g_radio.manager stopScan];
        [g_seen removeAllObjects];
        g_radio.scan = of;
        [g_radio search];
        done(ZH_ANSWER_OK, nil);
    });
}

static void connect(NSString *peer, zh_answer done) {
    NSUInteger mine = ++g_clock;
    ready(done, ^{
        if (g_left[peer].unsignedIntegerValue > mine) { done(ZH_ANSWER_CANCELLED, nil); return; }
        ZhBleDevice *d = g_devices[peer];
        if (d && d.link == ZhLinkReady) { done(ZH_ANSWER_OK, nil); return; }
        if (d) { [d.connects addObject:done]; return; }
        NSUUID *u = [[NSUUID alloc] initWithUUIDString:peer];
        CBPeripheral *p = g_seen[peer].peer ?: u ? [g_radio.manager retrievePeripheralsWithIdentifiers:@[ u ]].firstObject : nil;
        if (!p) { done(ZH_ANSWER_OK, @"Missing"); return; }
        d = [[ZhBleDevice alloc] initWith:p];
        [d.connects addObject:done];
        [d begin];
    });
}

static void disconnect(NSString *peer, zh_answer done) {
    if (!g_left) g_left = [NSMutableDictionary dictionary];
    g_left[peer] = @(++g_clock);
    ZhBleDevice *d = g_devices[peer];
    if (!d) { done(ZH_ANSWER_OK, nil); return; }
    for (zh_answer c in d.connects) c(ZH_ANSWER_CANCELLED, nil);
    [d.connects removeAllObjects];
    [d.leaves addObject:done];
    [d leave];
}

bool zh_ios_bluetooth(NSString *op, NSDictionary *a, zh_answer done) {
    if (![op hasPrefix:@"Ble"]) return false;
    dispatch_async(radio_queue(), ^{
        if ([op isEqualToString:@"BleScan"]) { scan(a[@"services"], done); return; }
        if ([op isEqualToString:@"BleStopScan"]) {
            g_stopped = ++g_clock;
            if (g_radio.scan) [g_radio.manager stopScan];
            g_radio.scan = nil;
            done(ZH_ANSWER_OK, nil);
            return;
        }
        if ([op isEqualToString:@"BleConnect"]) { connect(a[@"peer"], done); return; }
        if ([op isEqualToString:@"BleDisconnect"]) { disconnect(a[@"peer"], done); return; }
        NSDictionary *at = a[@"at"];
        ZhBleOp *o = [ZhBleOp new];
        o.what = op;
        o.done = done;
        if (at) {
            o.service = [CBUUID UUIDWithString:at[@"service"]];
            o.value = [CBUUID UUIDWithString:at[@"value"]];
            o.flag = [a[@"quiet"] boolValue] || [a[@"on"] boolValue];
            NSMutableData *bytes = [NSMutableData data];
            for (NSNumber *n in a[@"bytes"]) { uint8_t b = n.unsignedCharValue; [bytes appendBytes:&b length:1]; }
            o.bytes = bytes;
        }
        ZhBleDevice *d = g_devices[at ? at[@"peer"] : a[@"peer"]];
        if (d.link != ZhLinkReady || !d) { done(ZH_ANSWER_FAILED, NOT_CONNECTED); return; }
        [d.ops addObject:o];
        [d next];
    });
    return true;
}
#endif
