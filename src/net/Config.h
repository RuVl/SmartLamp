#pragma once
// Everything the network layer shares: database keys the panel binds to, the
// lamp's name, and the shape of its MQTT topics.

#include <Arduino.h>
#include <StringUtils.h>

#include "core/Flash.h"

namespace net
{
    // A core::Flash string as Arduino's flash-string type: String, ArduinoJson
    // and Settings read that one with aligned loads, as flash requires.
    inline const __FlashStringHelper* fs(core::Flash s)
    {
        return reinterpret_cast<const __FlashStringHelper*>(s.ptr());
    }

    // Keys the web panel binds widgets to. The panel reads and writes these in
    // the database directly; the code reads them back when it needs a value.
    constexpr size_t kWifiSsid = "wifi_ssid"_h;
    constexpr size_t kWifiPass = "wifi_pass"_h;
    constexpr size_t kMqttHost = "mqtt_host"_h;
    constexpr size_t kMqttPort = "mqtt_port"_h;
    constexpr size_t kMqttUser = "mqtt_user"_h;
    constexpr size_t kMqttPass = "mqtt_pass"_h;
    constexpr size_t kLampName = "lamp_name"_h;
    constexpr size_t kPairName = "pair_name"_h;
    // The address the broker last knew the lamp under. Not in the panel.
    constexpr size_t kMqttAddress = "mqtt_addr"_h;
    constexpr size_t kPanelPass = "panel_pass"_h;
    // The password of the lamp's own network (net/FirstRun.h). Not in the panel.
    constexpr size_t kApPass = "ap_pass"_h;
    // 1: a new lamp that has never been on a network; 2: has been, or its owner
    // chose to do without. Absent on lamps older than the first-start guide.
    constexpr size_t kSetup = "setup"_h;

    // The self-update (SelfUpdate.cpp).
    constexpr size_t kUpdateAuto = "update_auto"_h;     // the owner's switch
    constexpr size_t kUpdateIssued = "update_issued"_h; // of the newest update file seen
    constexpr size_t kUpdateTried = "update_tried"_h;   // the version being put in, across the restart
    constexpr size_t kUpdateFailed = "update_failed"_h; // the one that did not come up
    constexpr size_t kUpdateDone = "update_done"_h;     // the one that did
    constexpr size_t kUpdateNote = "update_note"_h;     // what the store says about it

    // The port to dial for what the database holds. An emptied number field is
    // saved as 0, and the panel's 1..65535 is checked by the browser alone.
    // An int on purpose: GyverDB's init() overwrites a value saved with the
    // other signedness, and the owner's port would be reset by an update.
    constexpr int kMqttDefaultPort = 1883;

    constexpr uint16_t mqttPort(int32_t stored)
    {
        return stored >= 1 && stored <= 65535 ? uint16_t(stored) : uint16_t(kMqttDefaultPort);
    }

    static_assert(mqttPort(0) == 1883 && mqttPort(-1) == 1883 && mqttPort(65536) == 1883 && mqttPort(8883) == 8883);

    // Ids of panel widgets that are not bound to the database.
    constexpr size_t kIdPower = "ui_power"_h;
    constexpr size_t kIdBrightness = "ui_brightness"_h;
    constexpr size_t kIdCategory = "ui_category"_h;
    constexpr size_t kIdEffect = "ui_effect"_h;
    constexpr size_t kIdBeacon = "ui_beacon"_h;
    constexpr size_t kIdFavourite = "ui_favourite"_h;
    constexpr size_t kIdCarousel = "ui_carousel"_h;
    constexpr size_t kIdShuffle = "ui_shuffle"_h;
    constexpr size_t kIdZone = "ui_zone"_h;
    constexpr size_t kIdSleep = "ui_sleep"_h;
    constexpr size_t kIdQuiet = "ui_quiet"_h;
    constexpr size_t kIdQuietFrom = "ui_quiet_from"_h;
    constexpr size_t kIdQuietTo = "ui_quiet_to"_h;
    constexpr size_t kIdAlarm = "ui_alarm"_h;
    constexpr size_t kIdAlarmAt = "ui_alarm_at"_h;
    constexpr size_t kIdAlarmDawn = "ui_alarm_dawn"_h;
    constexpr size_t kIdAlarmLight = "ui_alarm_light"_h;
    constexpr size_t kIdAlarmStop = "ui_alarm_stop"_h;
    constexpr size_t kIdWifiLed = "ui_wifi_led"_h;
    constexpr size_t kIdWifiState = "ui_wifi_state"_h;
    constexpr size_t kIdMqttLed = "ui_mqtt_led"_h;
    constexpr size_t kIdMqttState = "ui_mqtt_state"_h;
    constexpr size_t kIdInfo = "ui_info"_h;
    constexpr size_t kIdMem = "ui_mem"_h;
    constexpr size_t kIdLog = "ui_log"_h;
    constexpr size_t kIdWifiLog = "ui_wifi_log"_h;
    constexpr size_t kIdMqttLog = "ui_mqtt_log"_h;
    // Buttons get fixed ids rather than Settings' automatic ones: those count
    // the widgets built before them, and an effect's joystick takes one.
    constexpr size_t kIdWifiReconnect = "ui_wifi_reconnect"_h;
    constexpr size_t kIdMqttReconnect = "ui_mqtt_reconnect"_h;
    constexpr size_t kIdUpdate = "ui_update"_h;
    constexpr size_t kIdUpdateState = "ui_update_state"_h;
    constexpr size_t kIdRestart = "ui_restart"_h;
    constexpr size_t kIdStoreMem = "ui_store_mem"_h;
    constexpr size_t kIdStoreNote = "ui_store_note"_h;
    constexpr size_t kIdDeveloper = "ui_developer"_h;
    constexpr size_t kIdCheck = "ui_check"_h;

    constexpr size_t kIdService = "ui_service"_h;

    // What people read: as typed in the panel, "lamp-a4f2" from the MAC until
    // then. Cut to 24 Russian letters: it goes into the Home Assistant config,
    // which has to fit the TCP send buffer (tools/memory_budget.py).
    constexpr size_t kNameMax = 48;
    const String& lampName();

    // What machines read: the same name in Latin letters (core/Slug.h), for
    // topics, the lamp's own network and its host name.
    const String& lampAddress();

    // The paired lamp's address, made from the name typed for it by the same
    // rule its own is; empty without a pair.
    const String& pairAddress();

    void refreshNames();

    // "lamp/<address>/<suffix>"
    String topicOf(const String& address, const char* suffix);

    inline String topic(const char* suffix) { return topicOf(lampAddress(), suffix); }
}
