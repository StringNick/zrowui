package dev.zrowui.host;

import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.BluetoothStatusCodes;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanFilter;
import android.bluetooth.le.ScanRecord;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.location.LocationManager;
import android.os.Build;
import android.os.ParcelUuid;
import android.os.SystemClock;
import android.util.Log;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Bluetooth Low Energy, as the one that looks for devices. What states a device has is said in bluetooth.blood. Everything here runs on the UI thread:
 *  the callbacks of a connection are told to come there too. */
@SuppressWarnings("MissingPermission")
final class HostBluetooth {
    private HostBluetooth() {}

    /** `ANSWER_MS` is what the rules of Bluetooth give a device for an answer; the person may have to confirm a pairing in it. */
    private static final long CONNECT_MS = 10000, ANSWER_MS = 30000, LEAVE_MS = 3000, FOUND_MS = 1000, SCANS_MS = 31000;
    private static final int NO_SIGNAL = -127, LONGEST = 512, SCANS = 5;
    private static final String OFF = "Bluetooth is switched off", NOT_CONNECTED = "the device is not connected", NOT_TAKEN = "the system did not take it", MISSING = "";

    private static BluetoothAdapter adapter() {
        BluetoothManager m = Host.app.getSystemService(BluetoothManager.class);
        return m == null ? null : m.getAdapter();
    }

    static long caps(Context c) { return c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_BLUETOOTH_LE) ? HostAsks.BLUETOOTH : 0; }

    /** False for an ask that is not of this part. */
    static boolean serve(long id, String op, JSONObject a) throws JSONException {
        switch (op) {
            case "BleScan": scan(id, a.getJSONArray("services")); return true;
            case "BleStopScan":
                stopped = ++clock;
                if (scan != null) scan.end(Host.CANCELLED, null);
                HostAsks.done(id);
                return true;
            case "BleConnect": connect(id, a.getString("peer")); return true;
            case "BleDisconnect": disconnect(id, a.getString("peer")); return true;
            case "BleServices": {
                Device d = devices.get(a.getString("peer"));
                ask(d, new Op(id, op, null, null, null, false));
                return true;
            }
            case "BleRead": case "BleWrite": case "BleWatch": {
                JSONObject at = a.getJSONObject("at");
                boolean flag = op.equals("BleWrite") ? a.getBoolean("quiet") : op.equals("BleWatch") && a.getBoolean("on");
                ask(devices.get(at.getString("peer")), new Op(id, op, uuid(at.getString("service")), uuid(at.getString("value")), op.equals("BleWrite") ? bytes(a.getJSONArray("bytes")) : null, flag));
                return true;
            }
            default: return false;
        }
    }

    private static void fail(long id, String why) { HostAsks.fail(id, new Exception(why)); }

    /** The short ones come short (`ble_uuid`), and the system wants them whole. */
    private static UUID uuid(String s) {
        return UUID.fromString(s.length() == 36 ? s : "00000000".substring(s.length()) + s + "-0000-1000-8000-00805f9b34fb");
    }

    private static byte[] bytes(JSONArray a) throws JSONException {
        byte[] out = new byte[a.length()];
        for (int i = 0; i < out.length; i++) out[i] = (byte) a.getInt(i);
        return out;
    }

    private static JSONArray numbers(byte[] all) {
        JSONArray a = new JSONArray();
        if (all != null) for (byte b : all) a.put(b & 255);
        return a;
    }

    // ---- Allowed, and switched on ----

    /** Counts scans and connections asked for and taken back: one that was taken back while the question was open does not begin after it. */
    private static int clock, stopped;
    private static final Map<String, Integer> left = new HashMap<>();
    private static Boolean on;

    private static void ready(long id, Runnable yes) {
        HostPermission.when(id, "Bluetooth", () -> {
            if (on == null) {
                Host.app.registerReceiver(new BroadcastReceiver() {
                    @Override public void onReceive(Context c, Intent i) {
                        // Between the two the radio takes nothing any more, or nothing yet.
                        switched(i.getIntExtra(BluetoothAdapter.EXTRA_STATE, BluetoothAdapter.STATE_OFF) == BluetoothAdapter.STATE_ON);
                    }
                }, new IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED));
            }
            switched(adapter().isEnabled());
            if (on) yes.run(); else fail(id, OFF);
        });
    }

    private static void switched(boolean now) {
        if (on != null && on == now) return;
        on = now;
        Host.event("BleState", "on", now);
        if (now) return;
        // The system does not always say that a connection went with it.
        if (scan != null) scan.end(Host.FAILED, OFF);
        for (Device d : new ArrayList<>(devices.values())) d.end(OFF);
    }

    // ---- Looking for devices ----

    private static Scan scan;
    private static boolean away;
    /** Those of the last scan. The system connects best with the object it gave: it knows what kind of address the device has. */
    private static final Map<String, Seen> seen = new HashMap<>();

    private static final class Seen {
        final BluetoothDevice device;
        String name = "", toldName = "";
        final Set<String> services = new LinkedHashSet<>();
        int rssi = NO_SIGNAL, toldRssi, toldServices;
        long at;

        Seen(BluetoothDevice device) { this.device = device; }
    }

    private static void scan(long id, JSONArray services) throws JSONException {
        List<ScanFilter> of = new ArrayList<>();
        for (int i = 0; i < services.length(); i++) of.add(new ScanFilter.Builder().setServiceUuid(new ParcelUuid(uuid(services.getString(i)))).build());
        int mine = ++clock;
        ready(id, () -> {
            if (stopped > mine) { HostAsks.fail(id, Host.CANCELLED); return; }
            // Then the system finds nothing and does not say why.
            if (Build.VERSION.SDK_INT < 31 && !Host.app.getSystemService(LocationManager.class).isLocationEnabled()) { fail(id, "location is switched off, and this Android finds no devices without it"); return; }
            if (scan != null) scan.end(Host.CANCELLED, null);
            seen.clear();
            scan = new Scan(id, of);
            scan.start();
        });
    }

    /** When the last scans began. */
    private static final ArrayDeque<Long> begun = new ArrayDeque<>();

    private static final class Scan extends ScanCallback {
        /** 0 once it is answered. */
        private long id;
        private final List<ScanFilter> of;
        private boolean runs;

        Scan(long id, List<ScanFilter> of) { this.id = id; this.of = of; }

        void start() {
            BluetoothLeScanner s = adapter().getBluetoothLeScanner();
            if (runs || s == null) return;
            // A sixth scan within 30 seconds finds nothing, and the system says that only in its log. So it begins when it may.
            long now = SystemClock.elapsedRealtime(), wait = begun.size() < SCANS ? 0 : begun.peek() + SCANS_MS - now;
            if (wait > 0) {
                again(wait);
                began();
                return;
            }
            if (begun.size() == SCANS) begun.poll();
            begun.add(now);
            runs = true;
            try {
                s.startScan(of, new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(), this);
            } catch (IllegalStateException e) {
                onScanFailed(SCAN_FAILED_INTERNAL_ERROR);
                return;
            }
            // The system says only when it did not begin, and that soon.
            Host.MAIN.postDelayed(this::began, 500);
        }

        private void again(long ms) { Host.MAIN.postDelayed(() -> { if (scan == this && !away) start(); }, ms); }

        void stop() {
            BluetoothLeScanner s = adapter().getBluetoothLeScanner();
            if (runs && s != null) s.stopScan(this);
            runs = false;
        }

        private void began() {
            if (id != 0 && scan == this) HostAsks.done(id);
            id = 0;
        }

        void end(int status, String why) {
            stop();
            scan = null;
            if (id != 0) { if (why == null) HostAsks.fail(id, status); else fail(id, why); }
            id = 0;
        }

        @Override public void onScanFailed(int code) {
            if (scan != this) return;
            runs = false;
            if (id != 0) { end(Host.FAILED, "the scan did not begin (" + code + ")"); return; }
            Log.w(Host.TAG, "the scan did not go on (" + code + ")");
            again(10000);
        }

        @Override public void onScanResult(int type, ScanResult r) {
            if (scan != this) return;
            began();
            String peer = r.getDevice().getAddress();
            long now = SystemClock.elapsedRealtime();
            Seen s = seen.get(peer);
            boolean first = s == null;
            // Hundreds of these may come in a second: nothing is looked at before this.
            if (!first && now - s.at < FOUND_MS) return;
            if (first) seen.put(peer, s = new Seen(r.getDevice()));
            ScanRecord said = r.getScanRecord();
            String name = said == null ? null : said.getDeviceName();
            // The name from an earlier connection. It goes to another process, so not for each result.
            if (name == null && first) name = r.getDevice().getName();
            if (name != null) s.name = name;
            if (said != null && said.getServiceUuids() != null) for (ParcelUuid u : said.getServiceUuids()) s.services.add(u.toString());
            if (r.getRssi() != 127) s.rssi = r.getRssi();
            if (!first && s.name.equals(s.toldName) && s.services.size() == s.toldServices && Math.abs(s.rssi - s.toldRssi) < 4) return;
            s.at = now;
            s.toldName = s.name;
            s.toldServices = s.services.size();
            s.toldRssi = s.rssi;
            try {
                Host.event("BleFound", "peer", new JSONObject().put("id", peer).put("name", s.name).put("rssi", s.rssi).put("services", new JSONArray(s.services)));
            } catch (JSONException e) {
                throw new IllegalStateException(e);
            }
        }
    }

    /** The app is off the screen, or on it again. A scan costs much power and an app that nobody sees has no use for it. */
    static void left() { away = true; if (scan != null) scan.stop(); }
    static void back() { away = false; if (scan != null) scan.start(); }

    // ---- Devices ----

    private static final Map<String, Device> devices = new HashMap<>();

    private static void connect(long id, String peer) {
        int mine = ++clock;
        ready(id, () -> {
            if (left.getOrDefault(peer, 0) > mine) { HostAsks.fail(id, Host.CANCELLED); return; }
            Device d = devices.get(peer);
            if (d != null && d.link == Link.READY) { HostAsks.done(id); return; }
            if (d != null) { d.connects.add(id); return; }
            if (!BluetoothAdapter.checkBluetoothAddress(peer)) { HostAsks.missing(id); return; }
            d = new Device(peer, seen.containsKey(peer) ? seen.get(peer).device : adapter().getRemoteDevice(peer));
            d.connects.add(id);
            d.begin();
        });
    }

    private static void disconnect(long id, String peer) {
        left.put(peer, ++clock);
        Device d = devices.get(peer);
        if (d == null) { HostAsks.done(id); return; }
        for (long c : d.connects) HostAsks.fail(c, Host.CANCELLED);
        d.connects.clear();
        d.leaves.add(id);
        d.leave();
    }

    private static void ask(Device d, Op op) {
        if (d == null || d.link != Link.READY) { fail(op.id, NOT_CONNECTED); return; }
        d.ops.add(op);
        d.next();
    }

    private enum Link { CONNECTING, READY, LEAVING }

    /** One thing asked of a device. */
    private static final class Op {
        /** 0 for one that nobody waits for: what the app does not ask for, but the next one needs. */
        final long id;
        final String what;
        final UUID service, value;
        final byte[] bytes;
        /** `quiet` of a write, `on` of a watch. */
        final boolean flag;

        Op(long id, String what, UUID service, UUID value, byte[] bytes, boolean flag) {
            this.id = id; this.what = what; this.service = service; this.value = value; this.bytes = bytes; this.flag = flag;
        }

        void no(String why) { if (id == 0) return; if (why.equals(MISSING)) HostAsks.missing(id); else fail(id, why); }
    }

    /** One connection, from `BleConnect` to `BleLost`. The system takes one thing at a time for it and drops the others without a word, so they wait here. */
    private static final class Device extends BluetoothGattCallback {
        private static final UUID WATCHING = uuid("2902");
        final String peer;
        final BluetoothDevice remote;
        Link link = Link.CONNECTING;
        final List<Long> connects = new ArrayList<>(), leaves = new ArrayList<>();
        final ArrayDeque<Op> ops = new ArrayDeque<>();
        private Op now;
        private BluetoothGatt gatt;
        private Runnable late;
        private int mtu = 23, tries;
        /** The system knows its services. */
        private boolean listed;

        Device(String peer, BluetoothDevice remote) { this.peer = peer; this.remote = remote; }

        private void within(long ms, Runnable then) {
            calm();
            long since = SystemClock.elapsedRealtime();
            late = () -> {
                // The system had the app stopped: what the device said meanwhile comes only now.
                if (SystemClock.elapsedRealtime() - since > ms + 1000) within(2000, then); else then.run();
            };
            Host.MAIN.postDelayed(late, ms);
        }
        private void calm() { if (late != null) Host.MAIN.removeCallbacks(late); late = null; }

        void begin() {
            devices.put(peer, this);
            within(CONNECT_MS, () -> end("the device does not answer"));
            open();
        }

        private void open() {
            gatt = remote.connectGatt(Host.app, false, this, BluetoothDevice.TRANSPORT_LE, BluetoothDevice.PHY_LE_1M_MASK, Host.MAIN);
            if (gatt == null) end(NOT_TAKEN);
        }

        private void close() { if (gatt != null) { gatt.disconnect(); gatt.close(); } gatt = null; }

        void leave() {
            if (link == Link.LEAVING) return;
            if (link == Link.CONNECTING) { end(""); return; }
            link = Link.LEAVING;
            gatt.disconnect();
            within(LEAVE_MS, () -> end(""));
        }

        /** It is over, one way or another; `why` is empty when the app wanted it so. */
        void end(String why) {
            Link was = link;
            calm();
            close();
            devices.remove(peer);
            if (now != null) ops.addFirst(now);
            now = null;
            for (Op o : ops) o.no(NOT_CONNECTED);
            ops.clear();
            if (was != Link.CONNECTING) Host.event("BleLost", "peer", peer, "why", why);
            for (long id : leaves) HostAsks.done(id);
            if (connects.isEmpty()) return;
            if (was == Link.LEAVING && on) {
                Device again = new Device(peer, remote);
                again.connects.addAll(connects);
                again.begin();
                return;
            }
            for (long id : connects) fail(id, why);
        }

        @Override public void onConnectionStateChange(BluetoothGatt g, int status, int state) {
            if (g != gatt) return;
            if (state == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                if (link != Link.CONNECTING) return;
                link = Link.READY;
                calm();
                for (long id : connects) HostAsks.done(id);
                connects.clear();
                // Else a packet has 20 bytes. iOS does this by itself.
                ops.addFirst(new Op(0, "Mtu", null, null, null, false));
                next();
                return;
            }
            // The radio of many phones fails now and then at the first try, without a reason.
            if (link == Link.CONNECTING && status == 133 && tries++ < 2) {
                close();
                Host.MAIN.postDelayed(() -> { if (devices.get(peer) == this && link == Link.CONNECTING) open(); }, 300);
                return;
            }
            end(link == Link.LEAVING ? "" : lost(status));
        }

        // ---- One after the other ----

        void next() {
            while (link == Link.READY && now == null && !ops.isEmpty()) {
                now = ops.poll();
                if (now.value != null && !listed) { ops.addFirst(now); now = new Op(0, "BleServices", null, null, null, false); }
                // After that the device may not be asked anything any more.
                within(ANSWER_MS, () -> { Op o = now; now = null; o.no("the device does not answer"); end("the device does not answer"); });
                String no = start(now);
                if (no != null) refuse(no);
            }
        }

        private void refuse(String why) {
            Op o = now;
            now = null;
            calm();
            o.no(why);
            // Asked for only because the next one needs it.
            if (o.id == 0 && o.what.equals("BleServices") && !ops.isEmpty()) ops.poll().no(why);
        }

        /** Null when a callback will come, else why none will. */
        private String start(Op o) {
            switch (o.what) {
                case "Mtu": return gatt.requestMtu(517) ? null : NOT_TAKEN;
                case "BleServices": return gatt.discoverServices() ? null : NOT_TAKEN;
                default: break;
            }
            BluetoothGattCharacteristic c = find(o.service, o.value);
            if (c == null) return MISSING;
            int can = c.getProperties();
            switch (o.what) {
                case "BleRead":
                    if ((can & BluetoothGattCharacteristic.PROPERTY_READ) == 0) return "this value cannot be read";
                    return gatt.readCharacteristic(c) ? null : NOT_TAKEN;
                case "BleWrite":
                    if ((can & (o.flag ? BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE : BluetoothGattCharacteristic.PROPERTY_WRITE)) == 0) return "this value cannot be written so";
                    int room = o.flag ? quietMax() : LONGEST;
                    if (o.bytes.length > room) return "too long: " + o.bytes.length + " bytes, at most " + room;
                    return write(c, o.bytes, o.flag ? BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE : BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) ? null : NOT_TAKEN;
                default:
                    boolean tells = (can & BluetoothGattCharacteristic.PROPERTY_NOTIFY) != 0;
                    // The system only listens; the device has to be told, too.
                    BluetoothGattDescriptor d = c.getDescriptor(WATCHING);
                    if (!tells && (can & BluetoothGattCharacteristic.PROPERTY_INDICATE) == 0 || d == null) return "this value cannot be watched";
                    if (!gatt.setCharacteristicNotification(c, o.flag)) return NOT_TAKEN;
                    return write(d, !o.flag ? BluetoothGattDescriptor.DISABLE_NOTIFICATION_VALUE : tells ? BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                            : BluetoothGattDescriptor.ENABLE_INDICATION_VALUE) ? null : NOT_TAKEN;
            }
        }

        private int quietMax() { return Math.min(mtu - 3, LONGEST); }

        private BluetoothGattCharacteristic find(UUID service, UUID value) {
            for (BluetoothGattService s : gatt.getServices()) if (s.getUuid().equals(service) && s.getCharacteristic(value) != null) return s.getCharacteristic(value);
            return null;
        }

        @SuppressWarnings("deprecation")
        private boolean write(BluetoothGattCharacteristic c, byte[] bytes, int type) {
            if (Build.VERSION.SDK_INT >= 33) return gatt.writeCharacteristic(c, bytes, type) == BluetoothStatusCodes.SUCCESS;
            c.setWriteType(type);
            return c.setValue(bytes) && gatt.writeCharacteristic(c);
        }

        @SuppressWarnings("deprecation")
        private boolean write(BluetoothGattDescriptor d, byte[] bytes) {
            if (Build.VERSION.SDK_INT >= 33) return gatt.writeDescriptor(d, bytes) == BluetoothStatusCodes.SUCCESS;
            return d.setValue(bytes) && gatt.writeDescriptor(d);
        }

        private interface Said { void answer(long id); }

        /** The device has answered the one that is under way. */
        private void said(BluetoothGatt g, String what, int status, Said yes) {
            if (g != gatt || now == null || !now.what.equals(what)) return;
            if (status == BluetoothGatt.GATT_SUCCESS) {
                long id = now.id;
                now = null;
                calm();
                if (id != 0) yes.answer(id);
            } else {
                refuse(refused(status));
            }
            next();
        }

        @Override public void onMtuChanged(BluetoothGatt g, int now, int status) {
            if (g == gatt && status == BluetoothGatt.GATT_SUCCESS) mtu = now;
            said(g, "Mtu", status, id -> {});
        }

        @Override public void onServicesDiscovered(BluetoothGatt g, int status) {
            if (g == gatt && status == BluetoothGatt.GATT_SUCCESS) listed = true;
            said(g, "BleServices", status, id -> HostAsks.reply(id, "BleServices", "services", services(), "quiet_max", quietMax()));
        }

        /** From Android 12 on: what is known of its services is no longer so. */
        @Override public void onServiceChanged(BluetoothGatt g) { if (g == gatt) listed = false; }

        private JSONArray services() {
            JSONArray all = new JSONArray();
            try {
                for (BluetoothGattService s : gatt.getServices()) {
                    JSONArray values = new JSONArray();
                    for (BluetoothGattCharacteristic c : s.getCharacteristics()) {
                        int can = c.getProperties();
                        values.put(new JSONObject().put("id", c.getUuid().toString()).put("read", (can & BluetoothGattCharacteristic.PROPERTY_READ) != 0)
                                .put("write", (can & BluetoothGattCharacteristic.PROPERTY_WRITE) != 0).put("write_quiet", (can & BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE) != 0)
                                .put("watch", (can & (BluetoothGattCharacteristic.PROPERTY_NOTIFY | BluetoothGattCharacteristic.PROPERTY_INDICATE)) != 0));
                    }
                    all.put(new JSONObject().put("id", s.getUuid().toString()).put("values", values));
                }
            } catch (JSONException e) {
                throw new IllegalStateException(e);
            }
            return all;
        }

        // Android 13 gives the bytes along, older ones keep them in the value. Each calls only its own.
        @Override public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] bytes, int status) { said(g, "BleRead", status, id -> HostAsks.reply(id, "Bytes", "bytes", numbers(bytes))); }
        @Override @SuppressWarnings("deprecation") public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, int status) { onCharacteristicRead(g, c, c.getValue(), status); }
        @Override public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] bytes) {
            if (g != gatt || link != Link.READY) return;
            try {
                Host.event("BleValue", "at", new JSONObject().put("peer", peer).put("service", c.getService().getUuid().toString()).put("value", c.getUuid().toString()), "bytes", numbers(bytes));
            } catch (JSONException e) {
                throw new IllegalStateException(e);
            }
        }
        @Override @SuppressWarnings("deprecation") public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) { onCharacteristicChanged(g, c, c.getValue()); }

        /** Of a quiet one, too: then it says that there is room for the next. */
        @Override public void onCharacteristicWrite(BluetoothGatt g, BluetoothGattCharacteristic c, int status) { said(g, "BleWrite", status, HostAsks::done); }
        @Override public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor d, int status) { said(g, "BleWatch", status, HostAsks::done); }
    }

    /** Why a connection ended. The numbers are those of the radio. */
    private static String lost(int status) {
        switch (status) {
            case 8: return "the device is out of reach";
            case 19: case 20: case 21: return "the device ended the connection";
            case 5: case 6: case 61: return "the pairing is not right any more";
            default: return "the connection broke (" + status + ")";
        }
    }

    /** Why a device did not do it. */
    private static String refused(int status) {
        switch (status) {
            case BluetoothGatt.GATT_READ_NOT_PERMITTED: return "this value cannot be read";
            case BluetoothGatt.GATT_WRITE_NOT_PERMITTED: return "this value cannot be written";
            case BluetoothGatt.GATT_INSUFFICIENT_AUTHENTICATION: case BluetoothGatt.GATT_INSUFFICIENT_AUTHORIZATION: case BluetoothGatt.GATT_INSUFFICIENT_ENCRYPTION: return "the device wants to be paired first";
            case BluetoothGatt.GATT_INVALID_ATTRIBUTE_LENGTH: return "not the length this value has";
            default: return "the device refused (" + status + ")";
        }
    }
}
