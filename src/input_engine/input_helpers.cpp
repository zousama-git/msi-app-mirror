#include "input_engine/input_helpers.h"

namespace input_detail {
std::string CurrentTimestampStr() {
    std::time_t t = std::time(nullptr);
    std::tm tmBuf{};
    localtime_s(&tmBuf, &t);
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tmBuf);
    return buf;
}

json::Value ProfileToJson(const ControlProfile& p) {
    json::Object root;
    root["name"] = p.name;
    root["category"] = p.category;
    root["builtIn"] = p.builtIn;
    root["dpadEnabled"] = p.dpadEnabled;
    root["dpadX"] = static_cast<double>(p.dpadX);
    root["dpadY"] = static_cast<double>(p.dpadY);
    root["dpadRadius"] = static_cast<double>(p.dpadRadius);
    root["aimZoneX"] = static_cast<double>(p.aimZoneX);
    root["aimZoneY"] = static_cast<double>(p.aimZoneY);
    root["aimZoneW"] = static_cast<double>(p.aimZoneW);
    root["aimZoneH"] = static_cast<double>(p.aimZoneH);
    json::Array pkgArr;
    for (const auto& pkg : p.boundPackages) pkgArr.push_back(pkg);
    root["boundPackages"] = std::move(pkgArr);

    json::Object aim;
    aim["enabled"] = p.aim.enabled;
    aim["startStopVk"] = p.aim.startStopVk;
    aim["startStopLabel"] = p.aim.startStopLabel;
    aim["suspendVk"] = p.aim.suspendVk;
    aim["suspendLabel"] = p.aim.suspendLabel;
    aim["x"] = static_cast<double>(p.aim.x);
    aim["y"] = static_cast<double>(p.aim.y);
    aim["sensX"] = static_cast<double>(p.aim.sensX);
    aim["sensY"] = static_cast<double>(p.aim.sensY);
    aim["tweaks"] = p.aim.tweaks;
    aim["accel"] = p.aim.accel;
    aim["crosshair"] = p.aim.crosshair;
    aim["crosshairStyle"] = p.aim.crosshairStyle;
    aim["crosshairSize"] = p.aim.crosshairSize;
    aim["crosshairOpacity"] = p.aim.crosshairOpacity;
    aim["crosshairColor"] = p.aim.crosshairColor;
    aim["fireEnabled"] = p.aim.fireEnabled;
    aim["fireX"] = static_cast<double>(p.aim.fireX);
    aim["fireY"] = static_cast<double>(p.aim.fireY);
    aim["lookAroundEnabled"] = p.aim.lookAroundEnabled;
    aim["freeLookX"] = static_cast<double>(p.aim.freeLookX);
    aim["freeLookY"] = static_cast<double>(p.aim.freeLookY);
    aim["freeLookVk"] = p.aim.freeLookVk;
    aim["freeLookLabel"] = p.aim.freeLookLabel;
    aim["showKeys"] = p.aim.showKeys;
    root["aim"] = std::move(aim);

    json::Array arr;
    for (const auto& b : p.taps) {
        json::Object item;
        item["id"] = b.id;
        item["kind"] = b.kind;
        item["vk"] = b.vkCode;
        item["label"] = b.label;
        item["x"] = static_cast<double>(b.normX);
        item["y"] = static_cast<double>(b.normY);
        item["repeatCount"] = b.repeatCount;
        item["scriptText"] = b.scriptText;
        item["showKeys"] = b.showKeys;
        arr.push_back(std::move(item));
    }
    root["taps"] = std::move(arr);
    return json::Value(std::move(root));
}

ControlProfile JsonToProfile(const json::Value& obj, const std::string& fallbackName) {
    ControlProfile p;
    p.name = obj["name"].asString(fallbackName);
    p.category = obj["category"].asString("general");
    p.builtIn = obj["builtIn"].asBool(false);
    p.dpadEnabled = obj["dpadEnabled"].asBool(false);
    p.dpadX = static_cast<float>(obj["dpadX"].asDouble(0.18));
    p.dpadY = static_cast<float>(obj["dpadY"].asDouble(0.74));
    p.dpadRadius = static_cast<float>(obj["dpadRadius"].asDouble(0.085));
    p.aimZoneX = std::clamp(static_cast<float>(obj["aimZoneX"].asDouble(0.50)), 0.0f, 0.90f);
    p.aimZoneY = std::clamp(static_cast<float>(obj["aimZoneY"].asDouble(0.00)), 0.0f, 0.90f);
    p.aimZoneW = std::clamp(static_cast<float>(obj["aimZoneW"].asDouble(0.50)), 0.08f, 1.0f - p.aimZoneX);
    p.aimZoneH = std::clamp(static_cast<float>(obj["aimZoneH"].asDouble(1.00)), 0.08f, 1.0f - p.aimZoneY);
    if (obj.contains("boundPackages") && obj["boundPackages"].isArray()) {
        for (const auto& el : obj["boundPackages"].asArray()) {
            if (el.isString() && !el.asString().empty()) {
                p.boundPackages.push_back(el.asString());
            }
        }
    }

    if (obj.contains("aim") && obj["aim"].isObject()) {
        const auto& a = obj["aim"];
        p.aim.enabled = a["enabled"].asBool(p.category == "fps");
        p.aim.startStopVk = a["startStopVk"].asInt(VK_XBUTTON2);
        p.aim.startStopLabel = a["startStopLabel"].asString("X button2");
        p.aim.suspendVk = a["suspendVk"].asInt('X');
        p.aim.suspendLabel = a["suspendLabel"].asString("X");
        p.aim.x = std::clamp(static_cast<float>(a["x"].asDouble(0.8331)), 0.02f, 0.98f);
        p.aim.y = std::clamp(static_cast<float>(a["y"].asDouble(0.5185)), 0.02f, 0.98f);
        p.aim.sensX = std::clamp(static_cast<float>(a["sensX"].asDouble(1.30)), 0.05f, 20.0f);
        p.aim.sensY = std::clamp(static_cast<float>(a["sensY"].asDouble(1.70)), 0.05f, 20.0f);
        p.aim.tweaks = a["tweaks"].asInt(808016450);
        p.aim.accel = a["accel"].asBool(false);
        p.aim.crosshair = a["crosshair"].asBool(false);
        p.aim.crosshairStyle = a["crosshairStyle"].asString("Cross");
        p.aim.crosshairSize = std::clamp(a["crosshairSize"].asInt(1), 1, 20);
        p.aim.crosshairOpacity = std::clamp(a["crosshairOpacity"].asInt(100), 5, 100);
        p.aim.crosshairColor = a["crosshairColor"].asString("#FFFFFF");
        p.aim.fireEnabled = a["fireEnabled"].asBool(true);
        p.aim.fireX = std::clamp(static_cast<float>(a["fireX"].asDouble(0.8242)), 0.02f, 0.98f);
        p.aim.fireY = std::clamp(static_cast<float>(a["fireY"].asDouble(0.7898)), 0.02f, 0.98f);
        p.aim.lookAroundEnabled = a["lookAroundEnabled"].asBool(false);
        p.aim.freeLookX = static_cast<float>(a["freeLookX"].asDouble(-1.0));
        p.aim.freeLookY = static_cast<float>(a["freeLookY"].asDouble(-1.0));
        p.aim.freeLookVk = a["freeLookVk"].asInt(0);
        p.aim.freeLookLabel = a["freeLookLabel"].asString("");
        p.aim.showKeys = a["showKeys"].asBool(true);
    }

    if (obj.contains("taps") && obj["taps"].isArray()) {
        uint64_t pid = 20;
        int idx = 0;
        for (const auto& el : obj["taps"].asArray()) {
            KeyTapBinding b;
            b.id = el["id"].asString("node_" + std::to_string(++idx));
            b.kind = el["kind"].asString("tap");
            b.vkCode = el["vk"].asInt(VK_SPACE);
            b.label = el["label"].asString("Key");
            b.normX = std::clamp(static_cast<float>(el["x"].asDouble(0.5)), 0.02f, 0.98f);
            b.normY = std::clamp(static_cast<float>(el["y"].asDouble(0.5)), 0.02f, 0.98f);
            b.repeatCount = std::clamp(el["repeatCount"].asInt(5), 1, 50);
            b.scriptText = el["scriptText"].asString("tap 50 50\nWAIT 50");
            b.showKeys = el["showKeys"].asBool(true);
            b.pointerId = pid++;
            p.taps.push_back(std::move(b));
        }
    }
    return p;
}
void ComputeAimZoneBounds(float zoneX, float zoneY, float zoneW, float zoneH,
                          const AimPanShootConfig& cfg,
                          float& anchorX, float& anchorY,
                          float& minX, float& maxX,
                          float& minY, float& maxY) {
    float zx = std::clamp(zoneX, 0.0f, 0.90f);
    float zy = std::clamp(zoneY, 0.0f, 0.90f);
    float zw = std::clamp(zoneW, 0.08f, 1.0f - zx);
    float zh = std::clamp(zoneH, 0.08f, 1.0f - zy);
    minX = std::clamp(zx + 0.01f, 0.01f, 0.96f);
    maxX = std::clamp(zx + zw - 0.01f, minX + 0.04f, 0.99f);
    minY = std::clamp(zy + 0.01f, 0.01f, 0.96f);
    maxY = std::clamp(zy + zh - 0.01f, minY + 0.04f, 0.99f);
    float midX = (minX + maxX) * 0.5f;
    float midY = (minY + maxY) * 0.5f;
    anchorX = (cfg.x >= minX && cfg.x <= maxX) ? cfg.x : midX;
    anchorY = (cfg.y >= minY && cfg.y <= maxY) ? cfg.y : midY;
}

} // namespace input_detail
