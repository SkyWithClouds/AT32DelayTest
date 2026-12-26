#include "bridge.h"
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/atomic.h>
#include <ctype.h>

#define HID_SERVICE 0x1812
#define HID_REPORT 0x2a4d
#define MAX_INPUTS 8
static const struct bt_uuid_16 hid = BT_UUID_INIT_16(HID_SERVICE);
static const struct bt_uuid_16 report = BT_UUID_INIT_16(HID_REPORT);
static struct bt_conn *peer;
static atomic_t scanning, ready, discovering;
static struct k_spinlock cache_lock;
static struct {
    bt_addr_le_t addr;
    bool named;
    uint8_t priority;
} peers[32];
static unsigned found;
static struct bt_gatt_discover_params svc, chars, ccc[MAX_INPUTS];
static struct bt_gatt_subscribe_params sub[MAX_INPUTS];
static struct bt_gatt_read_params readback[MAX_INPUTS];
static struct bt_gatt_exchange_params mtu;
static unsigned inputs, current;
static uint16_t service_end;

static void send_state(uint8_t reason)
{
    LinkState state = {atomic_get(&ready), atomic_get(&scanning), reason};
    bridge_emit(EVT_BLE_STATE, &state, sizeof state);
}

static void abort_peer(struct bt_conn *conn)
{
    if (bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN)) send_state(1);
}

static void timeout(struct k_work *work)
{
    ARG_UNUSED(work);
    if (peer && !atomic_get(&ready)) abort_peer(peer);
}
static K_WORK_DELAYABLE_DEFINE(connect_timeout, timeout);

static void stop_scan(struct k_work *work)
{
    ARG_UNUSED(work);
    if (atomic_cas(&scanning, 1, 0)) {
        bt_le_scan_stop();
        send_state(0);
    }
}
static K_WORK_DELAYABLE_DEFINE(scan_timeout, stop_scan);

struct advert {
    bool hogp;
    ScanResult result;
};

static bool parse_ad(struct bt_data *ad, void *user)
{
    struct advert *a = user;
    switch (ad->type) {
    case BT_DATA_UUID16_SOME:
    case BT_DATA_UUID16_ALL:
    case BT_DATA_SVC_DATA16:
        for (unsigned i=0; i+1 < ad->data_len; i+=2) {
            if (sys_get_le16(ad->data+i) == HID_SERVICE) a->hogp = true;
            if (ad->type == BT_DATA_SVC_DATA16) break;
        }
        break;
    case BT_DATA_NAME_SHORTENED:
    case BT_DATA_NAME_COMPLETE: {
        size_t n = MIN((size_t)ad->data_len, sizeof a->result.name - 1);
        while (n && n < ad->data_len && (ad->data[n] & 0xc0) == 0x80) n--;
        memcpy(a->result.name, ad->data, n);
        a->result.name[n] = 0;
        break;
    }
    }
    return true;
}

static void seen(const bt_addr_le_t *addr, int8_t rssi, uint8_t type, struct net_buf_simple *buf)
{
    ARG_UNUSED(type);
    struct advert ad = {0};
    bt_data_parse(buf, parse_ad, &ad);
    bool named = ad.result.name[0] != 0;
    if (!ad.hogp && !named) return;
    char lower[sizeof ad.result.name];
    for (unsigned j=0; j<sizeof lower; j++)
        lower[j] = tolower((unsigned char)ad.result.name[j]);
    bool match = strstr(lower,"hitbox") || strstr(lower,"gamepad") ||
                 strstr(lower,"keyboard") || strstr(lower,"controller") ||
                 strstr(lower,"stick") || strstr(lower,"8bitdo");
    uint8_t priority = ad.hogp ? 2 : match ? 1 : 0;
    k_spinlock_key_t key = k_spin_lock(&cache_lock);
    unsigned i = 0;
    while (i < found && bt_addr_le_cmp(addr, &peers[i].addr)) i++;
    /* Reserve half the cache for HID and controller-like names. */
    bool emit = atomic_get(&scanning) && i < ARRAY_SIZE(peers) &&
                (i == found ? (priority || found < 16) :
                 (!peers[i].named && named) || (named && peers[i].priority < priority));
    if (emit) {
        if (i == found) {
            found++;
            peers[i].priority = priority;
        }
        ad.result.priority = MAX(priority, peers[i].priority);
        peers[i].priority = ad.result.priority;
        peers[i].addr = *addr;
        peers[i].named = named;
    }
    k_spin_unlock(&cache_lock, key);
    if (!emit) return;
    if (!named) strcpy(ad.result.name, "HID 1812");
    ad.result.rssi = rssi;
    memcpy(ad.result.mac, addr->a.val, 6);
    bridge_emit(EVT_SCAN_RESULT, &ad.result, sizeof ad.result);
}

static uint8_t notify(struct bt_conn *conn, struct bt_gatt_subscribe_params *param,
                      const void *data, uint16_t len)
{
    RadioReport r;
    bridge_stamp(&r);
    if (!data) return BT_GATT_ITER_STOP;
    if (conn != peer || !len) return BT_GATT_ITER_CONTINUE;
    if (len > REPORT_CAP) {
        bridge_emit(EVT_FAULT, NULL, 0);
        return BT_GATT_ITER_CONTINUE;
    }
    r.id = (uint8_t)(param - sub);
    r.size = len;
    memset(r.bytes, 0, sizeof r.bytes);
    memcpy(r.bytes, data, len);
    bridge_emit(EVT_HID_REPORT, &r, sizeof r);
    return BT_GATT_ITER_CONTINUE;
}

static uint8_t baseline(struct bt_conn *conn, uint8_t err, struct bt_gatt_read_params *param,
                        const void *data, uint16_t len)
{
    if (!err && data && conn == peer) notify(conn, &sub[param-readback], data, len);
    return BT_GATT_ITER_STOP;
}

static void subscribe_next(struct bt_conn *conn);

static void subscribed(struct bt_conn *conn, uint8_t err, struct bt_gatt_subscribe_params *param)
{
    if (conn != peer || param != &sub[current]) return;
    if (err) { abort_peer(conn); return; }
    if (++current < inputs) { subscribe_next(conn); return; }
    k_work_cancel_delayable(&connect_timeout);
    atomic_set(&ready, 1);
    send_state(0);
    /* Seed the idle baselines. Notify-only devices can be primed manually. */
    for (unsigned i=0; i<inputs; i++) {
        readback[i] = (struct bt_gatt_read_params){
            .func = baseline, .handle_count = 1, .single.handle = sub[i].value_handle
        };
        if (bt_gatt_read(conn, &readback[i])) break;
    }
}

static void subscribe_next(struct bt_conn *conn)
{
    struct bt_gatt_subscribe_params *p = &sub[current];
    p->notify = notify;
    p->subscribe = subscribed;
    p->value = BT_GATT_CCC_NOTIFY;
    p->disc_params = &ccc[current];
    atomic_set_bit(p->flags, BT_GATT_SUBSCRIBE_FLAG_VOLATILE);
    if (bt_gatt_subscribe(conn, p)) abort_peer(conn);
}

/* Every notifying Report characteristic is an Input Report. Bound automatic
 * CCC discovery at the next declaration, never at another Report's CCC. */
static uint8_t characteristic(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                              struct bt_gatt_discover_params *params)
{
    ARG_UNUSED(params);
    if (peer != conn) return BT_GATT_ITER_STOP;
    if (!attr) {
        if (!inputs) abort_peer(conn);
        else subscribe_next(conn);
        return BT_GATT_ITER_STOP;
    }
    if (inputs && sub[inputs-1].end_handle == service_end)
        sub[inputs-1].end_handle = attr->handle - 1;
    const struct bt_gatt_chrc *ch = attr->user_data;
    if (!bt_uuid_cmp(ch->uuid, &report.uuid) && (ch->properties & BT_GATT_CHRC_NOTIFY)) {
        if (inputs == MAX_INPUTS) {
            abort_peer(conn);
            return BT_GATT_ITER_STOP;
        }
        sub[inputs].value_handle = ch->value_handle;
        sub[inputs++].end_handle = service_end;
    }
    return BT_GATT_ITER_CONTINUE;
}

static uint8_t service(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                       struct bt_gatt_discover_params *params)
{
    ARG_UNUSED(params);
    if (peer != conn) return BT_GATT_ITER_STOP;
    if (!attr) { abort_peer(conn); return BT_GATT_ITER_STOP; }
    const struct bt_gatt_service_val *s = attr->user_data;
    service_end = s->end_handle;
    chars = (struct bt_gatt_discover_params){
        .start_handle=attr->handle+1, .end_handle=service_end,
        .type=BT_GATT_DISCOVER_CHARACTERISTIC, .func=characteristic
    };
    if (bt_gatt_discover(conn, &chars)) abort_peer(conn);
    return BT_GATT_ITER_STOP;
}

static void discover(struct bt_conn *conn)
{
    if (conn != peer || !atomic_cas(&discovering, 0, 1)) return;
    inputs = current = 0;
    memset(sub, 0, sizeof sub);
    memset(ccc, 0, sizeof ccc);
    svc = (struct bt_gatt_discover_params){
        .uuid = &hid.uuid, .start_handle=1, .end_handle=0xffff,
        .type=BT_GATT_DISCOVER_PRIMARY, .func=service
    };
    if (bt_gatt_discover(conn, &svc)) abort_peer(conn);
}

static void secured(struct bt_conn *conn, bt_security_t level, enum bt_security_err err)
{
    if (err || level < BT_SECURITY_L2) abort_peer(conn);
    else discover(conn);
}

static void encrypt(struct bt_conn *conn, uint8_t err, struct bt_gatt_exchange_params *params)
{
    ARG_UNUSED(params);
    ARG_UNUSED(err);
    if (conn != peer) return;
    if (bt_conn_get_security(conn) >= BT_SECURITY_L2) discover(conn);
    else if (bt_conn_set_security(conn, BT_SECURITY_L2)) abort_peer(conn);
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
    if (conn != peer) return;
    k_work_cancel_delayable(&connect_timeout);
    atomic_clear(&ready);
    atomic_clear(&discovering);
    peer = NULL;
    bt_conn_unref(conn);
    send_state(reason);
}

static void connected(struct bt_conn *conn, uint8_t err)
{
    if (err) { disconnected(conn, err); return; }
    mtu.func = encrypt;
    if (bt_gatt_exchange_mtu(conn, &mtu)) encrypt(conn, 0, &mtu);
}

BT_CONN_CB_DEFINE(callbacks) = {
    .connected=connected, .disconnected=disconnected, .security_changed=secured
};

int hogp_init(uint8_t mac[6])
{
    int err = bt_enable(NULL);
    if (err) return err;
    if ((err = settings_load())) return err;
    bt_set_bondable(true);
    bt_addr_le_t identity;
    size_t count = 1;
    bt_id_get(&identity, &count);
    if (!count) return -ENOENT;
    memcpy(mac, identity.a.val, 6);
    return 0;
}

static void connect_to(const uint8_t *mac)
{
    k_work_cancel_delayable(&scan_timeout);
    stop_scan(NULL);
    bt_addr_le_t addr;
    bool match = false;
    k_spinlock_key_t key = k_spin_lock(&cache_lock);
    for (unsigned i=0; i<found; i++) {
        if (!memcmp(peers[i].addr.a.val, mac, 6)) {
            addr = peers[i].addr;
            match = true;
            break;
        }
    }
    k_spin_unlock(&cache_lock, key);
    if (!match || peer || bt_conn_le_create(&addr, BT_CONN_LE_CREATE_CONN,
                                           BT_LE_CONN_PARAM_DEFAULT, &peer)) {
        send_state(2);
        return;
    }
    k_work_reschedule(&connect_timeout, K_SECONDS(15));
}

void hogp_command(const Frame *cmd)
{
    switch (cmd->op) {
    case CMD_BLE_SCAN_START: {
        if (cmd->len != 4 || peer) break;
        uint32_t ms = sys_get_le32(cmd->payload);
        k_work_cancel_delayable(&scan_timeout);
        stop_scan(NULL);
        k_spinlock_key_t key = k_spin_lock(&cache_lock);
        found = 0;
        k_spin_unlock(&cache_lock, key);
        atomic_set(&scanning, 1);
        if (bt_le_scan_start(BT_LE_SCAN_ACTIVE, seen)) {
            atomic_clear(&scanning);
            break;
        }
        k_work_reschedule(&scan_timeout, K_MSEC(ms));
        send_state(0);
        return;
    }
    case CMD_BLE_SCAN_STOP:
        k_work_cancel_delayable(&scan_timeout);
        stop_scan(NULL);
        return;
    case CMD_BLE_CONNECT:
        if (cmd->len == 6) { connect_to(cmd->payload); return; }
        break;
    case CMD_BLE_DISCONNECT:
        stop_scan(NULL);
        if (peer) abort_peer(peer);
        else send_state(0);
        return;
    case CMD_GET_STATUS:
        send_state(0);
        return;
    }
    bridge_emit(EVT_FAULT, NULL, 0);
}
