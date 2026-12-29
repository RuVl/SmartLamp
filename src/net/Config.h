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
    constexpr size_t kPanelPass = "panel_pass"_h;
    // The password of the lamp's own network (net/FirstRun.h). Not in the panel.
    constexpr size_t kApPass = "ap_pass"_h;
    // 1: a new lamp that has never been on a network; 2: has been, or its owner
    // chose to do without. Absent on lamps older than the first-start guide.
    constexpr size_t kSetup = "setup"_h;

    // Ids of panel widgets that are not bound to the database.
    constexpr size_t kIdPower = "ui_power"_h;
    constexpr size_t kIdBrightness = "ui_brightness"_h;
    constexpr size_t kIdCategory = "ui_category"_h;
    constexpr size_t kIdEffect = "ui_effect"_h;
    constexpr size_t kIdZone = "ui_zone"_h;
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
    constexpr size_t kIdRestart = "ui_restart"_h;
    constexpr size_t kIdErase = "ui_erase"_h;
    constexpr size_t kIdEraseSure = "ui_erase_sure"_h;
    constexpr size_t kIdCheck = "ui_check"_h;
    constexpr size_t kIdStoreMem = "ui_store_mem"_h;
    constexpr size_t kIdStoreNote = "ui_store_note"_h;
    constexpr size_t kIdDeveloper = "ui_developer"_h;

    // "lamp-a4f2" from the MAC until the owner names it in the panel.
    const String& lampName();

    const String& pairName();

    void refreshNames();

    // "lamp/<name>/<suffix>"
    String topicOf(const String& name, const char* suffix);

    inline String topic(const char* suffix) { return topicOf(lampName(), suffix); }
}
