// TinyUSB composite device: one CDC-ACM port for the protocol and one HID interface with a
// keyboard (report 1) and consumer control (report 2) for shortcuts and media keys.
#include "usb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "class/hid/hid_device.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tusb_cdc_acm.h"
#include "ble.h"
#include "hosts.h"

static const char *TAG = "usb";

#define PROTO_LINE_MAX 8192
#define RX_QUEUE_LEN 16

enum { ITF_CDC = 0, ITF_CDC_DATA, ITF_HID, ITF_TOTAL };
enum { REPORT_KEYBOARD = 1, REPORT_CONSUMER = 2 };
#define EP_CDC_NOTIF 0x81
#define EP_CDC_OUT 0x02
#define EP_CDC_IN 0x82
#define EP_HID_IN 0x83
#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_DESC_LEN)

static const uint8_t s_hid_report[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(REPORT_KEYBOARD)),
    TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(REPORT_CONSUMER)),
};

static const uint8_t s_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CONFIG_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, EP_CDC_NOTIF, 8, EP_CDC_OUT, EP_CDC_IN, 64),
    TUD_HID_DESCRIPTOR(ITF_HID, 5, HID_ITF_PROTOCOL_NONE, sizeof(s_hid_report), EP_HID_IN, 16, 10),
};

static const tusb_desc_device_t s_device_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A,  // Espressif
    .idProduct = 0x4003,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

static char s_serial[24];
static const char *s_strings[] = {
    (const char[]){0x09, 0x04},  // English
    "Knobbi",                    // manufacturer
    "Knobbi",                    // product: knobd finds the board by this name
    s_serial,                    // "knobbi-<mac>"
    "Knobbi Serial",
    "Knobbi Keys",
};

static QueueHandle_t s_rx_queue;
static QueueHandle_t s_hid_queue;
static SemaphoreHandle_t s_tx_lock;
static volatile bool s_connected;
static char s_line[PROTO_LINE_MAX];
static size_t s_len;
static bool s_overflow;

// ---- HID callbacks required by TinyUSB ------------------------------------------

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance) { return s_hid_report; }

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type, uint8_t *buffer,
                               uint16_t reqlen)
{
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type, uint8_t const *buffer,
                           uint16_t bufsize)
{
}

// ---- CDC ------------------------------------------------------------------------

static void push_line(char *line)
{
    usb_rx_item_t item = {.line = line, .host = HOST_USB, .event = RX_LINE};
    if (xQueueSend(s_rx_queue, &item, 0) != pdTRUE) {
        free(line);
    }
}

static void on_rx(int itf, cdcacm_event_t *event)
{
    uint8_t buf[256];
    size_t n = 0;
    if (!s_connected) {
        // A host that sends data is there, whatever DTR says: macOS does not always report the
        // DTR change when a port is reopened, and the board would stay "disconnected" for good.
        s_connected = true;
        usb_rx_item_t hello = {.line = NULL};
        xQueueSend(s_rx_queue, &hello, 0);
    }
    while (tinyusb_cdcacm_read(itf, buf, sizeof buf, &n) == ESP_OK && n > 0) {
        for (size_t i = 0; i < n; i++) {
            char c = (char)buf[i];
            if (c == '\n') {
                if (!s_overflow && s_len > 0) {
                    char *line = malloc(s_len + 1);
                    if (line) {
                        memcpy(line, s_line, s_len);
                        line[s_len] = '\0';
                        push_line(line);
                    }
                }
                s_len = 0;
                s_overflow = false;
            } else if (c != '\r') {
                if (s_len < PROTO_LINE_MAX - 1) {
                    s_line[s_len++] = c;
                } else {
                    s_overflow = true;  // drop the rest of an over-long line
                }
            }
        }
    }
}

static void on_line_state(int itf, cdcacm_event_t *event)
{
    bool dtr = event->line_state_changed_data.dtr;
    if (dtr != s_connected) {  // knobd opened the port (say hello) or closed it
        usb_rx_item_t item = {.line = NULL, .host = HOST_USB, .event = dtr ? RX_UP : RX_DOWN};
        xQueueSend(s_rx_queue, &item, 0);
    }
    s_connected = dtr;
    ESP_LOGI(TAG, "host %s", dtr ? "connected" : "disconnected");
}

bool usb_host_connected(void) { return s_connected; }

// A live bus: a computer is on the cable and awake. Pulled out while the board runs on (battery),
// the USB peripheral only notices that the bus went quiet (suspend); then keys go by Bluetooth.
// Pulled out while on battery, the bus does not always go quiet enough for a suspend; the battery
// measurement sees the 5 V go away instead (usb_power_lost) and that counts as unplugged.
static volatile bool s_unpowered;

bool usb_mounted(void) { return tud_mounted() && !tud_suspended() && !s_unpowered; }

bool usb_present(void) { return tud_mounted() && !s_unpowered; }  // maybe a sleeping Mac (remote wakeup) or no cable

static void host_gone(void)
{
    if (s_connected) {
        s_connected = false;
        usb_rx_item_t item = {.line = NULL, .host = HOST_USB, .event = RX_DOWN};
        xQueueSend(s_rx_queue, &item, 0);
    }
}

// TinyUSB: bus quiet (cable out, or the Mac sleeps) / back / host gone. knobd's port may still be
// open after a resume; then it counts as connected again.
void tud_suspend_cb(bool remote_wakeup_en) { host_gone(); }

void tud_umount_cb(void) { host_gone(); }

void tud_mount_cb(void) { s_unpowered = false; }

void usb_power_lost(void)
{
    s_unpowered = true;
    host_gone();
}

void usb_power_back(void) { s_unpowered = false; }

void tud_resume_cb(void)
{
    if (!s_connected && tud_cdc_n_connected(0)) {
        s_connected = true;
        usb_rx_item_t item = {.line = NULL, .host = HOST_USB, .event = RX_UP};
        xQueueSend(s_rx_queue, &item, 0);
    }
}

void usb_write_line(const char *line)
{
    if (!s_connected) {
        return;
    }
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    size_t len = strlen(line);
    const uint8_t *p = (const uint8_t *)line;
    for (int round = 0; round < 2; round++) {
        while (len > 0) {
            size_t n = tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0, p, len);
            p += n;
            len -= n;
            if (n == 0 && tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, pdMS_TO_TICKS(50)) != ESP_OK) {
                goto out;  // host stopped reading
            }
        }
        if (round == 0) {
            p = (const uint8_t *)"\n";
            len = 1;
        }
    }
    tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, pdMS_TO_TICKS(20));
out:
    xSemaphoreGive(s_tx_lock);
}

// ---- HID keys -------------------------------------------------------------------

typedef struct {
    uint8_t report;    // REPORT_KEYBOARD or REPORT_CONSUMER
    uint8_t modifier;
    uint16_t code;     // keycode or consumer usage
} hid_press_t;

static void hid_wait_ready(void)
{
    for (int i = 0; i < 50 && !tud_hid_ready(); i++) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

static void hid_task(void *arg)
{
    hid_press_t press;
    while (true) {
        xQueueReceive(s_hid_queue, &press, portMAX_DELAY);
        keys_route_t route = hosts_keys_route();
        if (route == KEYS_BLE) {  // the Mac in use is not the one on the cable: Bluetooth
            if (press.report == REPORT_KEYBOARD) {
                ble_send_keyboard(press.modifier, (uint8_t)press.code);
            } else {
                ble_send_consumer(press.code);
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (route != KEYS_USB || !tud_mounted()) {
            continue;
        }
        if (tud_suspended()) {
            tud_remote_wakeup();
        }
        hid_wait_ready();
        if (press.report == REPORT_KEYBOARD) {
            uint8_t keys[6] = {(uint8_t)press.code};
            tud_hid_keyboard_report(REPORT_KEYBOARD, press.modifier, keys);
            vTaskDelay(pdMS_TO_TICKS(20));
            hid_wait_ready();
            tud_hid_keyboard_report(REPORT_KEYBOARD, 0, NULL);
        } else {
            uint16_t usage = press.code;
            tud_hid_report(REPORT_CONSUMER, &usage, sizeof usage);
            vTaskDelay(pdMS_TO_TICKS(20));
            hid_wait_ready();
            usage = 0;
            tud_hid_report(REPORT_CONSUMER, &usage, sizeof usage);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static uint8_t keycode(const char *k)
{
    size_t n = strlen(k);
    if (n == 1 && k[0] >= 'a' && k[0] <= 'z') {
        return HID_KEY_A + (k[0] - 'a');
    }
    if (n == 1 && k[0] >= '1' && k[0] <= '9') {
        return HID_KEY_1 + (k[0] - '1');
    }
    if (n == 1 && k[0] == '0') {
        return HID_KEY_0;
    }
    if (k[0] == 'f' && n >= 2 && n <= 3) {
        int f = atoi(k + 1);
        if (f >= 1 && f <= 12) {
            return HID_KEY_F1 + (f - 1);
        }
    }
    static const struct {
        const char *name;
        uint8_t code;
    } named[] = {
        {"space", HID_KEY_SPACE}, {"enter", HID_KEY_ENTER}, {"esc", HID_KEY_ESCAPE},
        {"tab", HID_KEY_TAB}, {"backspace", HID_KEY_BACKSPACE}, {"up", HID_KEY_ARROW_UP},
        {"down", HID_KEY_ARROW_DOWN}, {"left", HID_KEY_ARROW_LEFT}, {"right", HID_KEY_ARROW_RIGHT},
    };
    for (size_t i = 0; i < sizeof named / sizeof named[0]; i++) {
        if (strcmp(k, named[i].name) == 0) {
            return named[i].code;
        }
    }
    return 0;
}

bool usb_send_keys(const char *spec)
{
    char buf[48];
    strlcpy(buf, spec, sizeof buf);
    hid_press_t press = {.report = REPORT_KEYBOARD};
    char *save = NULL;
    for (char *part = strtok_r(buf, "+", &save); part; part = strtok_r(NULL, "+", &save)) {
        if (strcmp(part, "cmd") == 0) {
            press.modifier |= KEYBOARD_MODIFIER_LEFTGUI;
        } else if (strcmp(part, "shift") == 0) {
            press.modifier |= KEYBOARD_MODIFIER_LEFTSHIFT;
        } else if (strcmp(part, "alt") == 0) {
            press.modifier |= KEYBOARD_MODIFIER_LEFTALT;
        } else if (strcmp(part, "ctrl") == 0) {
            press.modifier |= KEYBOARD_MODIFIER_LEFTCTRL;
        } else if (!(press.code = keycode(part))) {
            return false;
        }
    }
    return press.code && hosts_keys_route() != KEYS_NONE && xQueueSend(s_hid_queue, &press, 0) == pdTRUE;
}

bool usb_send_media(const char *name)
{
    static const struct {
        const char *name;
        uint16_t usage;
    } media[] = {
        {"play_pause", HID_USAGE_CONSUMER_PLAY_PAUSE}, {"next", HID_USAGE_CONSUMER_SCAN_NEXT_TRACK},
        {"prev", HID_USAGE_CONSUMER_SCAN_PREVIOUS_TRACK}, {"vol_up", HID_USAGE_CONSUMER_VOLUME_INCREMENT},
        {"vol_down", HID_USAGE_CONSUMER_VOLUME_DECREMENT}, {"mute", HID_USAGE_CONSUMER_MUTE},
    };
    for (size_t i = 0; i < sizeof media / sizeof media[0]; i++) {
        if (strcmp(name, media[i].name) == 0) {
            hid_press_t press = {.report = REPORT_CONSUMER, .code = media[i].usage};
            return hosts_keys_route() != KEYS_NONE && xQueueSend(s_hid_queue, &press, 0) == pdTRUE;
        }
    }
    return false;
}

// ---- init -----------------------------------------------------------------------

esp_err_t usb_init(QueueHandle_t *rx_queue)
{
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(s_serial, sizeof s_serial, "knobbi-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);

    s_rx_queue = xQueueCreate(RX_QUEUE_LEN, sizeof(usb_rx_item_t));
    s_hid_queue = xQueueCreate(8, sizeof(hid_press_t));
    s_tx_lock = xSemaphoreCreateMutex();
    *rx_queue = s_rx_queue;

    const tinyusb_config_t cfg = {
        .device_descriptor = &s_device_desc,
        .string_descriptor = s_strings,
        .string_descriptor_count = sizeof s_strings / sizeof s_strings[0],
        .external_phy = false,
        .configuration_descriptor = s_config_desc,
    };
    ESP_RETURN_ON_ERROR(tinyusb_driver_install(&cfg), TAG, "driver");

    const tinyusb_config_cdcacm_t acm = {
        .usb_dev = TINYUSB_USBDEV_0,
        .cdc_port = TINYUSB_CDC_ACM_0,
        .callback_rx = on_rx,
        .callback_line_state_changed = on_line_state,
    };
    ESP_RETURN_ON_ERROR(tusb_cdc_acm_init(&acm), TAG, "cdc");
    xTaskCreate(hid_task, "hid", 3072, NULL, 5, NULL);
    ESP_LOGI(TAG, "USB ready, serial %s", s_serial);
    return ESP_OK;
}
