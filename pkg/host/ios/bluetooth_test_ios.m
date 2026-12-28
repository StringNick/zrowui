// Made-up devices for the simulator, which has no Bluetooth: they take the calls of `bluetooth_ios.m` and call back as those of a radio do. Only in an app that
// is started with ZROWUI_TEST_BLUETOOTH: `1`, `denied` for a person who says no, `off` for Bluetooth that is switched on 15 seconds later.
#import "zh_ios.h"

#if ZH_USE_BLUETOOTH && TARGET_OS_SIMULATOR
#import <CoreBluetooth/CoreBluetooth.h>

static NSString *const TEXT = @"7E570002-1F2E-4B6A-9C1D-3A5B7C9D1E2F", *const QUIET = @"7E570003-1F2E-4B6A-9C1D-3A5B7C9D1E2F";

static CBManagerAuthorization g_allowed = CBManagerAuthorizationNotDetermined;
static bool started_with(const char *word) { const char *v = getenv("ZROWUI_TEST_BLUETOOTH"); return v && (!word || !strcmp(v, word)); }

bool zh_ios_test_bluetooth(void) { return started_with(NULL); }
CBManagerAuthorization zh_ios_test_bluetooth_allowed(void) { return g_allowed; }

@class ZhTestService;
@interface ZhTestValue : NSObject
@property (nonatomic) CBUUID *UUID;
@property (nonatomic) CBCharacteristicProperties properties;
@property (nonatomic) NSData *value;
@property (nonatomic) BOOL isNotifying;
@property (nonatomic, weak) ZhTestService *service;
@end
@implementation ZhTestValue
@end

@interface ZhTestService : NSObject
@property (nonatomic) CBUUID *UUID;
@property (nonatomic) NSArray<ZhTestValue *> *all, *characteristics;
@end
@implementation ZhTestService
@end

@interface ZhTestPeer : NSObject
@property (nonatomic) NSUUID *identifier;
@property (nonatomic) NSString *name;
@property (nonatomic) NSArray<CBUUID *> *tells;
@property (nonatomic) int rssi;
@property (nonatomic) CBPeripheralState state;
@property (nonatomic, weak) id<CBPeripheralDelegate> delegate;
@property (nonatomic) NSArray<ZhTestService *> *all, *services;
@property (nonatomic) BOOL canSendWriteWithoutResponse;
@property (nonatomic) dispatch_queue_t queue;
@property (nonatomic, copy) void (^ends)(NSError *e);
@end

@interface ZhTestRadio : NSObject
@property (nonatomic) CBManagerState state;
@property (nonatomic, weak) id<CBCentralManagerDelegate> delegate;
@property (nonatomic) dispatch_queue_t queue;
@property (nonatomic) NSArray<ZhTestPeer *> *peers;
@property (nonatomic) NSArray<CBUUID *> *looking;
@property (nonatomic) NSUInteger ticks;
@end

static ZhTestService *service(NSString *uuid, NSArray<NSArray *> *values) {
    ZhTestService *s = [ZhTestService new];
    s.UUID = [CBUUID UUIDWithString:uuid];
    NSMutableArray *all = [NSMutableArray array];
    for (NSArray *v in values) {
        ZhTestValue *c = [ZhTestValue new];
        c.UUID = [CBUUID UUIDWithString:v[0]];
        c.properties = [v[1] unsignedIntegerValue];
        c.value = v[2];
        c.service = s;
        [all addObject:c];
    }
    s.all = all;
    return s;
}

@implementation ZhTestPeer
- (void)soon:(void (^)(id<CBPeripheralDelegate> d, CBPeripheral *me))work {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_MSEC), self.queue, ^{ if (self.state == CBPeripheralStateConnected && self.delegate) work(self.delegate, (CBPeripheral *)self); });
}
- (NSUInteger)maximumWriteValueLengthForType:(CBCharacteristicWriteType)type { return type == CBCharacteristicWriteWithResponse ? 512 : 182; }
- (void)discoverServices:(NSArray *)of {
    (void)of;
    [self soon:^(id<CBPeripheralDelegate> d, CBPeripheral *me) { self.services = self.all; [d peripheral:me didDiscoverServices:nil]; }];
}
- (void)discoverCharacteristics:(NSArray *)of forService:(ZhTestService *)s {
    (void)of;
    [self soon:^(id<CBPeripheralDelegate> d, CBPeripheral *me) { s.characteristics = s.all; [d peripheral:me didDiscoverCharacteristicsForService:(CBService *)s error:nil]; }];
}
- (void)readValueForCharacteristic:(ZhTestValue *)c { [self soon:^(id<CBPeripheralDelegate> d, CBPeripheral *me) { [d peripheral:me didUpdateValueForCharacteristic:(CBCharacteristic *)c error:nil]; }]; }
- (void)setNotifyValue:(BOOL)on forCharacteristic:(ZhTestValue *)c {
    [self soon:^(id<CBPeripheralDelegate> d, CBPeripheral *me) { c.isNotifying = on; [d peripheral:me didUpdateNotificationStateForCharacteristic:(CBCharacteristic *)c error:nil]; }];
}
- (void)writeValue:(NSData *)bytes forCharacteristic:(ZhTestValue *)c type:(CBCharacteristicWriteType)type {
    if (type == CBCharacteristicWriteWithoutResponse) {
        self.canSendWriteWithoutResponse = NO;
        [self soon:^(id<CBPeripheralDelegate> d, CBPeripheral *me) { self.canSendWriteWithoutResponse = YES; [d peripheralIsReadyToSendWriteWithoutResponse:me]; }];
        return;
    }
    [self soon:^(id<CBPeripheralDelegate> d, CBPeripheral *me) {
        c.value = bytes;
        [d peripheral:me didWriteValueForCharacteristic:(CBCharacteristic *)c error:nil];
        // How a device goes away by itself can be tried so.
        if ([bytes isEqual:[@"bye" dataUsingEncoding:NSUTF8StringEncoding]]) self.ends([NSError errorWithDomain:CBErrorDomain code:CBErrorPeripheralDisconnected userInfo:nil]);
    }];
}
@end

@implementation ZhTestRadio
- (ZhTestPeer *)peer:(NSString *)number name:(NSString *)name tells:(NSArray<CBUUID *> *)tells rssi:(int)rssi {
    ZhTestPeer *p = [ZhTestPeer new];
    p.identifier = [[NSUUID alloc] initWithUUIDString:[@"7E570000-0000-4000-8000-0000000000" stringByAppendingString:number]];
    p.name = name;
    p.tells = tells;
    p.rssi = rssi;
    p.queue = self.queue;
    p.all = @[
        service(@"180F", @[ @[ @"2A19", @(CBCharacteristicPropertyRead | CBCharacteristicPropertyNotify), [NSData dataWithBytes:"\x58" length:1] ] ]),
        service(@"180D", @[ @[ @"2A37", @(CBCharacteristicPropertyNotify), [NSData dataWithBytes:"\0\x3c" length:2] ] ]),
        service(@"7E570001-1F2E-4B6A-9C1D-3A5B7C9D1E2F", @[ @[ TEXT, @(CBCharacteristicPropertyRead | CBCharacteristicPropertyWrite), [@"hello" dataUsingEncoding:NSUTF8StringEncoding] ],
                                                              @[ QUIET, @(CBCharacteristicPropertyWriteWithoutResponse), [NSData data] ] ]),
    ];
    __weak ZhTestPeer *weak = p;
    p.ends = ^(NSError *e) {
        ZhTestPeer *q = weak;
        q.state = CBPeripheralStateDisconnected;
        for (ZhTestService *s in q.all) for (ZhTestValue *c in s.all) c.isNotifying = NO;
        dispatch_async(self.queue, ^{ [self.delegate centralManager:(CBCentralManager *)self didDisconnectPeripheral:(CBPeripheral *)q error:e]; });
    };
    return p;
}

- (void)turn:(CBManagerState)state { self.state = state; [self.delegate centralManagerDidUpdateState:(CBCentralManager *)self]; }

- (void)begin {
    self.peers = @[ [self peer:@"01" name:@"Test lamp" tells:@[ [CBUUID UUIDWithString:@"180F"], [CBUUID UUIDWithString:@"180D"] ] rssi:-48],
                    [self peer:@"02" name:nil tells:@[] rssi:-71], [self peer:@"03" name:@"Out of reach" tells:@[ [CBUUID UUIDWithString:@"180F"] ] rssi:-93] ];
    // The person needs a moment for the question.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), self.queue, ^{
        g_allowed = started_with("denied") ? CBManagerAuthorizationDenied : CBManagerAuthorizationAllowedAlways;
        [self turn:started_with("denied") ? CBManagerStateUnauthorized : started_with("off") ? CBManagerStatePoweredOff : CBManagerStatePoweredOn];
        if (started_with("off")) dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC), self.queue, ^{ [self turn:CBManagerStatePoweredOn]; });
        [self tick];
    });
}

- (void)tick {
    self.ticks++;
    for (ZhTestPeer *p in self.peers) {
        bool wanted = self.looking && !self.looking.count;
        for (CBUUID *u in self.looking) wanted |= [p.tells containsObject:u];
        NSDictionary *said = p.name ? @{ CBAdvertisementDataLocalNameKey : p.name, CBAdvertisementDataServiceUUIDsKey : p.tells } : @{};
        // The one without a name stands still, the others move about.
        int rssi = p.rssi - (p.name ? (int)(self.ticks / 10 % 3) * 5 : 0);
        if (wanted && p.state == CBPeripheralStateDisconnected) [self.delegate centralManager:(CBCentralManager *)self didDiscoverPeripheral:(CBPeripheral *)p advertisementData:said RSSI:@(rssi)];
        ZhTestValue *heart = p.all[1].all[0];
        if (heart.isNotifying && self.ticks % 10 == 0) {
            uint8_t now[2] = { 0, (uint8_t)(60 + self.ticks / 10 % 40) };
            heart.value = [NSData dataWithBytes:now length:2];
            [p.delegate peripheral:(CBPeripheral *)p didUpdateValueForCharacteristic:(CBCharacteristic *)heart error:nil];
        }
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC), self.queue, ^{ [self tick]; });
}

- (void)scanForPeripheralsWithServices:(NSArray<CBUUID *> *)of options:(NSDictionary *)o { (void)o; self.looking = of ?: @[]; }
- (void)stopScan { self.looking = nil; }
- (NSArray *)retrievePeripheralsWithIdentifiers:(NSArray<NSUUID *> *)of { return [self.peers filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"identifier IN %@", of]]; }
- (void)connectPeripheral:(ZhTestPeer *)p options:(NSDictionary *)o {
    (void)o;
    p.state = CBPeripheralStateConnecting;
    if (p == self.peers[2]) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC), self.queue, ^{
        if (p.state != CBPeripheralStateConnecting) return;
        p.state = CBPeripheralStateConnected;
        [self.delegate centralManager:(CBCentralManager *)self didConnectPeripheral:(CBPeripheral *)p];
    });
}
- (void)cancelPeripheralConnection:(ZhTestPeer *)p { if (p.state != CBPeripheralStateDisconnected) p.ends(nil); }
@end

CBCentralManager *zh_ios_test_bluetooth_manager(id<CBCentralManagerDelegate> d, dispatch_queue_t q) {
    ZhTestRadio *r = [ZhTestRadio new];
    r.delegate = d;
    r.queue = q;
    [r begin];
    return (CBCentralManager *)r;
}
#endif
