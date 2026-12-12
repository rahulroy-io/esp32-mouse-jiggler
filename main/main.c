// ESP32 BLE HID "mouse jiggler" — acts as a standard Bluetooth mouse (HOGP),
// supports multiple simultaneous host connections, and sends a tiny move-and-
// return movement to every connected host on an interval so they never idle-sleep.
//
// Target name: "MX Master 3". Jiggle interval: see JIGGLE_INTERVAL_MS below.

#include <string.h>
#include <math.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

// Provided by NimBLE's NVS-backed bond store (enabled via CONFIG_BT_NIMBLE_NVS_PERSIST=y).
void ble_store_config_init(void);

#define TAG "jiggler"
#define DEV_NAME "MX Master 3"

#ifdef CONFIG_BT_NIMBLE_MAX_CONNECTIONS
#define MAX_CONN CONFIG_BT_NIMBLE_MAX_CONNECTIONS
#else
#define MAX_CONN 4
#endif

#define JIGGLE_INTERVAL_MS (90 * 1000)      // seconds between jiggle cycles (1.5 min)
#define JIGGLE_RADIUS_PX   5                // circle radius in pixels (~75% smaller than 19px)
#define JIGGLE_STEPS       8                // steps per revolution (closed loop = net zero)
#define JIGGLE_STEP_MS     60               // ms per step -> ~4px/step, 2x faster (still valid, not noise)
#define JIGGLE_CIRCLE_PI   3.14159265358979f

// ---------------------------------------------------------------------------
// HID mouse report descriptor: 5 buttons + relative X/Y + wheel, no report id.
// Report payload is therefore: [buttons, X, Y, wheel] (4 bytes).
// ---------------------------------------------------------------------------
static const uint8_t hid_mouse_desc[] = {
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x05, 0x09,        //     Usage Page (Button)
    0x19, 0x01,        //     Usage Minimum (Button 1)
    0x29, 0x05,        //     Usage Maximum (Button 5)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x75, 0x01,        //     Report Size (1)
    0x95, 0x05,        //     Report Count (5)
    0x81, 0x02,        //     Input (Data,Var,Abs)
    0x75, 0x03,        //     Report Size (3)
    0x95, 0x01,        //     Report Count (1)
    0x81, 0x03,        //     Input (Const,Var,Abs)  -- padding
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x09, 0x38,        //     Usage (Wheel)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x03,        //     Report Count (3)
    0x81, 0x06,        //     Input (Data,Var,Rel)
    0xC0,              //   End Collection
    0xC0,              // End Collection
};

// HID Information: bcdHID=1.11 (LE), country=0, flags=NormallyConnectable
// (matches Espressif esp_hid: {0x11, 0x01, 0x00, 0x02/0x03})
static const uint8_t hid_info_val[4] = { 0x11, 0x01, 0x00, 0x02 };
// Report Reference descriptor value: [Report ID=0x00, Type=Input(0x01)]
static const uint8_t rpt_ref_val[2] = { 0x00, 0x01 };

// 16-bit UUIDs
static const ble_uuid16_t uuid_hid_svc    = BLE_UUID16_INIT(0x1812);
static const ble_uuid16_t uuid_hid_info   = BLE_UUID16_INIT(0x2A4A);
static const ble_uuid16_t uuid_report_map = BLE_UUID16_INIT(0x2A4B);
static const ble_uuid16_t uuid_ctrl_pt    = BLE_UUID16_INIT(0x2A4C);
static const ble_uuid16_t uuid_report     = BLE_UUID16_INIT(0x2A4D);
static const ble_uuid16_t uuid_rpt_ref    = BLE_UUID16_INIT(0x2908);
static const ble_uuid16_t uuid_proto_mode = BLE_UUID16_INIT(0x2A4E);
// HOGP-mandatory services Windows expects: DIS (PnP ID) + Battery
static const ble_uuid16_t uuid_dis_svc   = BLE_UUID16_INIT(0x180A);
static const ble_uuid16_t uuid_pnp_id    = BLE_UUID16_INIT(0x2A50);
static const ble_uuid16_t uuid_bas_svc   = BLE_UUID16_INIT(0x180F);
static const ble_uuid16_t uuid_bat_lvl   = BLE_UUID16_INIT(0x2A19);

// PnP ID: vendor-ID source=0x0002 (BT SIG), VID=0x303A (Espressif, LE),
// PID=0x1200, product version 1. Exactly 7 bytes, no strlen truncation.
static const uint8_t pnp_id_val[7]  = { 0x02, 0x00, 0x3A, 0x30, 0x00, 0x12, 0x01 };
static const uint8_t bat_level_val[1] = { 100 };

// HID Protocol Mode: 0 = Boot Report, 1 = Report Protocol (our default).
static uint8_t s_protocol_mode = 1;

// Value handle of the Report characteristic (used for notifications)
static uint16_t s_report_val_handle = 0;

// Connected host handles
static uint16_t s_conns[MAX_CONN];
static volatile int s_nconn = 0;

// Per-connection readiness gate. A host is only eligible to receive HID
// reports once it has (a) encrypted the link and (b) subscribed to the Input
// Report (CCCD notify). Notifying before either is a protocol violation that
// makes some Windows hosts abort the connection within ~300 ms (reason 0x13).
static bool s_conn_ready[MAX_CONN];
static portMUX_TYPE s_conn_mux = portMUX_INITIALIZER_UNLOCKED;

static void conn_set(uint16_t ch)
{
    portENTER_CRITICAL(&s_conn_mux);
    for (int i = 0; i < s_nconn; i++) {
        if (s_conns[i] == ch) { s_conn_ready[i] = true; break; }
    }
    portEXIT_CRITICAL(&s_conn_mux);
}

static bool conn_is_ready(uint16_t ch)
{
    bool r = false;
    portENTER_CRITICAL(&s_conn_mux);
    for (int i = 0; i < s_nconn; i++) {
        if (s_conns[i] == ch) { r = s_conn_ready[i]; break; }
    }
    portEXIT_CRITICAL(&s_conn_mux);
    return r;
}

static int hid_access(uint16_t conn_handle, uint16_t attr_handle,
                      struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    int rc;
    ESP_LOGI(TAG, "gatt op=%d handle=%d", ctxt->op, attr_handle);
    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        if (ble_uuid_cmp(ctxt->chr->uuid, &uuid_hid_info.u) == 0) {
            rc = os_mbuf_append(ctxt->om, hid_info_val, sizeof(hid_info_val));
            return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        if (ble_uuid_cmp(ctxt->chr->uuid, &uuid_report_map.u) == 0) {
            rc = os_mbuf_append(ctxt->om, hid_mouse_desc, sizeof(hid_mouse_desc));
            return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        if (ble_uuid_cmp(ctxt->chr->uuid, &uuid_proto_mode.u) == 0) {
            rc = os_mbuf_append(ctxt->om, &s_protocol_mode, 1);
            return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        if (ble_uuid_cmp(ctxt->chr->uuid, &uuid_report.u) == 0) {
            // HIDS Table 2.4: Input Report must be readable - return a valid
            // idle report [buttons=0, X=0, Y=0, wheel=0] (never zero-length).
            static const uint8_t idle_rpt[4] = { 0 };
            rc = os_mbuf_append(ctxt->om, idle_rpt, sizeof(idle_rpt));
            return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        return BLE_ATT_ERR_UNLIKELY;

    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        if (ble_uuid_cmp(ctxt->chr->uuid, &uuid_ctrl_pt.u) == 0) {
            // HID Control Point (suspend/resume/etc.): accept and ignore.
            return 0;
        }
        if (ble_uuid_cmp(ctxt->chr->uuid, &uuid_proto_mode.u) == 0) {
            uint8_t v = 0;
            os_mbuf_copydata(ctxt->om, 0, 1, &v);
            s_protocol_mode = v;  // 0 = Boot Report, 1 = Report Protocol
            ESP_LOGI(TAG, "protocol mode set to %d", v);
            return 0;
        }
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;

    case BLE_GATT_ACCESS_OP_READ_DSC:
        if (ble_uuid_cmp(ctxt->dsc->uuid, &uuid_rpt_ref.u) == 0) {
            rc = os_mbuf_append(ctxt->om, rpt_ref_val, sizeof(rpt_ref_val));
            return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        return BLE_ATT_ERR_UNLIKELY;

    case BLE_GATT_ACCESS_OP_WRITE_DSC:
        return 0; // CCCD writes are handled by the NimBLE stack

    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
}

// --- DIS (PnP ID) + Battery access callbacks -------------------------------
static int pnp_access(uint16_t conn_handle, uint16_t attr_handle,
                      struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        int rc = os_mbuf_append(ctxt->om, pnp_id_val, sizeof(pnp_id_val));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int bat_access(uint16_t conn_handle, uint16_t attr_handle,
                      struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        int rc = os_mbuf_append(ctxt->om, bat_level_val, sizeof(bat_level_val));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def hid_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &uuid_hid_svc.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {
                .uuid = &uuid_hid_info.u,
                .access_cb = hid_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC,
            },
            {
                .uuid = &uuid_report_map.u,
                .access_cb = hid_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC,
            },
            {
                // Protocol Mode (0x2A4E): hosts read/write this to select the
                // Report Protocol. Its absence is a known cause of
                // "connected but no mouse movement" on Windows HOGP hosts.
                .uuid = &uuid_proto_mode.u,
                .access_cb = hid_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC |
                         BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC |
                         BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = &uuid_ctrl_pt.u,
                .access_cb = hid_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC |
                         BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = &uuid_report.u,
                .access_cb = hid_access,
                // HOGP requires an encrypted link for HID; READ per HIDS 2.4,
                // and *_ENC forces the host to pair before reading/subscribing
                // (NOTIFY_INDICATE_ENC also protects the CCCD write in this fork).
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY |
                         BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC,
                .val_handle = &s_report_val_handle,
                .descriptors = (struct ble_gatt_dsc_def[]){
                    {
                        .uuid = &uuid_rpt_ref.u,
                        .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC,
                        .access_cb = hid_access,
                    },
                    {
                        0, // end of descriptors
                    }
                },
            },
            {
                0, // end of characteristics
            }
        },
    },
    {
        // Device Information service (HOGP-mandatory; Windows reads the
        // PnP ID during initial enumeration)
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &uuid_dis_svc.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {
                .uuid = &uuid_pnp_id.u,
                .access_cb = pnp_access,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {
                0, // end of characteristics
            }
        },
    },
    {
        // Battery service (HOGP-mandatory for BLE HID peripherals)
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &uuid_bas_svc.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {
                .uuid = &uuid_bat_lvl.u,
                .access_cb = bat_access,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {
                0, // end of characteristics
            }
        },
    },
    {
        0, // end of services
    },
};

// ---------------------------------------------------------------------------
// Connection bookkeeping
// ---------------------------------------------------------------------------
static void add_conn(uint16_t ch)
{
    portENTER_CRITICAL(&s_conn_mux);
    for (int i = 0; i < s_nconn; i++) {
        if (s_conns[i] == ch) { portEXIT_CRITICAL(&s_conn_mux); return; }
    }
    if (s_nconn < MAX_CONN) {
        s_conns[s_nconn] = ch;
        s_conn_ready[s_nconn] = false; // not eligible until enc + subscribe
        s_nconn++;
    }
    portEXIT_CRITICAL(&s_conn_mux);
}

static void remove_conn(uint16_t ch)
{
    portENTER_CRITICAL(&s_conn_mux);
    for (int i = 0; i < s_nconn; i++) {
        if (s_conns[i] == ch) {
            for (int j = i; j < s_nconn - 1; j++) {
                s_conns[j] = s_conns[j + 1];
                s_conn_ready[j] = s_conn_ready[j + 1];
            }
            s_nconn--;
            break;
        }
    }
    portEXIT_CRITICAL(&s_conn_mux);
}

// ---------------------------------------------------------------------------
// Advertising (restart until MAX_CONN hosts are connected)
// ---------------------------------------------------------------------------
static int gap_event(struct ble_gap_event *event, void *arg);

static void start_adv(void)
{
    if (s_nconn >= MAX_CONN) return;
    if (ble_gap_adv_active()) return;

    struct ble_hs_adv_fields fields = { 0 };
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (uint8_t *)DEV_NAME;
    fields.name_len = strlen(DEV_NAME);
    fields.name_is_complete = 1;
    fields.tx_pwr_lvl_is_present = 1;
    fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    // Advertise the HOGP service UUID so hosts can classify us as an HID mouse.
    fields.uuids16 = &uuid_hid_svc;
    fields.num_uuids16 = 1;
    fields.uuids16_is_complete = 1;
    // Appearance: HID Mouse (0x03C2, BT SIG assigned numbers).
    fields.appearance = 0x03C2;
    fields.appearance_is_present = 1;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv_set_fields rc=%d", rc);
        return;
    }

    struct ble_gap_adv_params params = { 0 };
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    // Public identity = controller BD_ADDR: stable across reboots so
    // NVS-persisted bonds stay valid and hosts can auto-reconnect.
    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER,
                           &params, gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv_start rc=%d", rc);
        return;
    }
    ESP_LOGI(TAG, "advertising as \"%s\" (%d/%d conn)", DEV_NAME, s_nconn, MAX_CONN);
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            uint16_t ch = event->connect.conn_handle;
            add_conn(ch);
            // NOTE: no ble_gap_security_initiate() here on purpose. A
            // peripheral-initiated Security Request races the host's own
            // connection setup; on some Windows hosts (Intel AX211) the
            // controller rejects it (BLE_ERR_CMD_DISALLOWED 0x20C) and the link
            // collapses within the same millisecond. Pairing is instead driven
            // by the host via the *_ENC attribute flags, which is what works.
            ESP_LOGI(TAG, "host connected (handle=%d, total=%d)", ch, s_nconn);
            if (s_nconn < MAX_CONN) start_adv(); // allow more hosts to join
        } else {
            start_adv();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        remove_conn(event->disconnect.conn.conn_handle);
        ESP_LOGI(TAG, "host disconnected (handle=%d, reason=%d, total=%d)",
                 event->disconnect.conn.conn_handle, event->disconnect.reason, s_nconn);
        start_adv();
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        // The peer re-pairs (e.g. Windows was removed & re-added) while we
        // still hold its old bond. Espressif esp_hid pattern: sacrifice the
        // stale bond, accept the new pairing - otherwise the stack silently
        // ignores the request and Windows shows "try connecting your device
        // again" forever. Only RETRY after a successful delete; otherwise the
        // stack would loop on a bond it could not remove.
        struct ble_gap_conn_desc desc;
        uint16_t ch = event->repeat_pairing.conn_handle;
        int rc = ble_gap_conn_find(ch, &desc);
        if (rc == 0) {
            rc = ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        ESP_LOGI(TAG, "repeat pairing: ch=%d delete rc=%d", ch, rc);
        return rc == 0 ? BLE_GAP_REPEAT_PAIRING_RETRY
                       : BLE_GAP_REPEAT_PAIRING_IGNORE;
    }

    case BLE_GAP_EVENT_SUBSCRIBE:
        ESP_LOGI(TAG, "subscribe: ch=%d attr=%d notify=%d indicate=%d reason=%d",
                 event->subscribe.conn_handle, event->subscribe.attr_handle,
                 event->subscribe.cur_notify, event->subscribe.cur_indicate,
                 event->subscribe.reason);
        // Mark the host eligible for HID reports once it subscribes (notify)
        // to the Input Report characteristic.
        if (event->subscribe.attr_handle == s_report_val_handle &&
            (event->subscribe.cur_notify || event->subscribe.cur_indicate)) {
            conn_set(event->subscribe.conn_handle);
            ESP_LOGI(TAG, "ch=%d subscribed to report -> eligible",
                     event->subscribe.conn_handle);
        }
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        ESP_LOGI(TAG, "enc change: ch=%d status=%d",
                 event->enc_change.conn_handle, event->enc_change.status);
        // If encryption succeeded, the link may already be eligible pending
        // only the subscription; readiness is gated on both via conn_set above.
        return 0;

    default:
        return 0;
    }
}

// ---------------------------------------------------------------------------
// Jiggle: send move(+delta) then move(-delta) to every connected host
// ---------------------------------------------------------------------------
static void notify_mouse_xy(uint16_t ch, int dx, int dy)
{
    // Never notify a host that has not encrypted + subscribed: sending a HID
    // report over an unencrypted/unsubscribed link makes some Windows hosts
    // abort the connection (~300 ms, reason 0x13).
    if (!conn_is_ready(ch)) return;
    uint8_t rpt[4] = { 0x00, (uint8_t)(int8_t)dx, (uint8_t)(int8_t)dy, 0x00 }; // buttons,X,Y,wheel
    struct os_mbuf *om = ble_hs_mbuf_from_flat(rpt, sizeof(rpt));
    if (om == NULL) return;
    int rc = ble_gatts_notify_custom(ch, s_report_val_handle, om);
    if (rc != 0) {
        ESP_LOGW(TAG, "notify handle=%d rc=%d", ch, rc);
    }
}

// Trace one slow circle on the host: JIGGLE_STEPS relative moves around a
// JIGGLE_RADIUS_PX circle. Deltas come from consecutive ROUNDED absolute
// positions, so the loop closes exactly - net-zero drift per revolution.
static void jiggle_circle(uint16_t ch)
{
    const int n = JIGGLE_STEPS;
    int prev_x = JIGGLE_RADIUS_PX, prev_y = 0; // position at angle 0
    for (int k = 1; k <= n; k++) {
        float a = 2.0f * JIGGLE_CIRCLE_PI * (float)k / (float)n;
        int x = (int)lroundf((float)JIGGLE_RADIUS_PX * cosf(a));
        int y = (int)lroundf((float)JIGGLE_RADIUS_PX * sinf(a));
        notify_mouse_xy(ch, x - prev_x, y - prev_y);
        prev_x = x; prev_y = y;
        vTaskDelay(pdMS_TO_TICKS(JIGGLE_STEP_MS));
    }
}

static void do_jiggle(void)
{
    if (s_nconn <= 0) {
        ESP_LOGI(TAG, "jiggle tick: no hosts connected");
        return;
    }
    // Snapshot only hosts that are encrypted AND subscribed (eligible). A
    // freshly-connected host that has not finished pairing/subscription is
    // skipped rather than notified.
    uint16_t snap[MAX_CONN];
    int n = 0;
    portENTER_CRITICAL(&s_conn_mux);
    for (int i = 0; i < s_nconn && i < MAX_CONN; i++) {
        if (s_conn_ready[i]) snap[n++] = s_conns[i];
    }
    portEXIT_CRITICAL(&s_conn_mux);

    if (n == 0) {
        ESP_LOGI(TAG, "jiggle tick: %d conn(s), 0 eligible yet", s_nconn);
        return;
    }
    for (int i = 0; i < n; i++) {
        jiggle_circle(snap[i]);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    ESP_LOGI(TAG, "jiggled %d host(s)", n);
}

static void jiggle_task(void *arg)
{
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(JIGGLE_INTERVAL_MS));
        do_jiggle();
    }
}

// ---------------------------------------------------------------------------
// NimBLE host + app init
// ---------------------------------------------------------------------------
static void on_reset(int reason)
{
    ESP_LOGE(TAG, "nimble reset, reason=%d", reason);
}

static void on_sync(void)
{
    // Verify the HID service actually made it into the live attribute table
    // (handles are assigned by the host task before sync - not at add_svcs).
    uint16_t handle = 0;
    int rc = ble_gatts_find_chr(&uuid_hid_svc.u, &uuid_report.u, NULL, &handle);
    if (rc != 0 || handle == 0 || handle != s_report_val_handle) {
        ESP_LOGE(TAG, "HID Report lookup rc=%d, table=%u, registered=%u",
                 rc, (unsigned)handle, (unsigned)s_report_val_handle);
        return;
    }
    ESP_LOGI(TAG, "HID Report registered at handle=%u", (unsigned)handle);

    // Identity is the controller's public BD_ADDR (installed by the port
    // before sync) - stable across reboots, so bonds persist meaningfully.
    start_adv();
}

static void host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void app_main(void)
{
    // NVS (required by NimBLE / BT controller calibration)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(nimble_port_init());

    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;

    // Headless Just-Works bonding with NVS persistence.
    // (sm_bonding=1, sm_sc=1, sm_mitm=0, io_cap=NoInputNoOutput are already
    //  the ESP-IDF NimBLE defaults; only the key-distribution masks need setting.)
    ble_hs_cfg.sm_our_key_dist |= BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist |= BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_store_config_init();

    // GAP + GATT services, then our custom HID service
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_ERROR_CHECK(ble_gatts_count_cfg(hid_svcs));
    ESP_LOGI(TAG, "count_cfg ok");
    ESP_ERROR_CHECK(ble_gatts_add_svcs(hid_svcs));

    ESP_ERROR_CHECK(ble_svc_gap_device_name_set(DEV_NAME));
    // GAP Appearance characteristic = Mouse (matches the advertised 0x03C2)
    ble_svc_gap_device_appearance_set(0x03C2);

    nimble_port_freertos_init(host_task);

    xTaskCreate(jiggle_task, "jiggle", 4096, NULL, 5, NULL);

    ESP_LOGI(TAG, "mouse jiggler ready");
}