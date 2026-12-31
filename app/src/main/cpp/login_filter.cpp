#include "login_filter.hpp"
#include <string_view>
#include <string>
namespace {
constexpr int string_type = 4, table_type = 5, number_type = 3;
double raw_number(const LuaApi& api, lua_State* state, const char* key, bool* missing = nullptr) {
    api.pushstring(state, key);
    api.rawget(state, 2);
    const int type=api.type(state, -1);
    if (missing) *missing=type==0;
    const double value = type == number_type ? api.tonumber(state, -1) : -1;
    api.settop(state, -2);
    return value;
}
void raw_integer(const LuaApi& api, lua_State* state, const char* key, int value) {
    api.pushstring(state, key);
    api.pushinteger(state, value);
    api.rawset(state, 2);
}
int raw_version(const LuaApi& api, lua_State* state, const char* key) {
    api.pushstring(state, key); api.rawget(state, 2);
    int version = 0;
    if (api.type(state, -1) == string_type) {
        std::size_t size = 0;
        const char* text = api.tolstring(state, -1, &size);
        // The Android client receives updates as cloud patches, so its runtime
        // version can differ from every value seen at build time. Accept any
        // well-formed dotted triple and normalize it to the Apple target.
        if (text && size >= 5 && size <= 16) {
            const std::string_view value(text, size);
            int parts = 0; std::size_t digits = 0; bool valid = true;
            for (char c : value) {
                if (c == '.') {
                    if (digits == 0 || parts == 2) { valid = false; break; }
                    ++parts; digits = 0;
                } else if (c >= '0' && c <= '9') {
                    ++digits;
                } else { valid = false; break; }
            }
            if (valid && parts == 2 && digits > 0) version = 1;
        }
    }
    api.settop(state, -2);
    return version;
}
void raw_string(const LuaApi& api, lua_State* state, const char* key, const char* value) {
    api.pushstring(state, key); api.pushstring(state, value); api.rawset(state, 2);
}
void raw_extra_params_model(const LuaApi& api, lua_State* state) {
    api.pushstring(state, "ExtraParams"); api.rawget(state, 2);
    if (api.type(state, -1) == string_type) {
        std::size_t size = 0;
        const char* text = api.tolstring(state, -1, &size);
        if (text && size > 0) {
            const std::string_view value(text, size);
            const std::string_view marker = "\"model\":\"";
            const auto pos = value.find(marker);
            if (pos != std::string_view::npos) {
                const auto start = pos + marker.size();
                const auto end = value.find('"', start);
                if (end != std::string_view::npos) {
                    std::string rebuilt(value.substr(0, start));
                    rebuilt += "iPhone 18 Pro";
                    rebuilt += value.substr(end);
                    api.pushstring(state, "ExtraParams");
                    api.pushstring(state, rebuilt.c_str());
                    api.rawset(state, 2);
                }
            }
        }
    }
    api.settop(state, -2);
}
bool accepted_login_channel(int channel) {
    // Values come from the official client's eBuildChannel metadata:
    // Official 23, Oppo 6, T233 33, IOS 888. Other channels stay unchanged.
    return channel == 23 || channel == 6 || channel == 33 || channel == 888;
}
int raw_package(const LuaApi& api, lua_State* state, const char* key) {
    api.pushstring(state, key); api.rawget(state, 2);
    int package = 0;
    const int type = api.type(state, -1);
    if (type == string_type) {
        std::size_t size = 0;
        const char* text = api.tolstring(state, -1, &size);
        package = -1;
        if (text && size > 0) {
            const std::string_view value(text, size);
            if (value == "com.miniworldroyale.sparkgame") package = 1;
            else if (value == "com.miniworldroyale.sparkgame.meta") package = 2;
            else if (value == "com.miniworldroyale.sparkgame.nearme.gamecenter") package = 3;
        }
    } else if (type != 0) {
        package = -1;
    }
    api.settop(state, -2);
    return package;
}
}
FilterResult apply_login_filter(const LuaApi& api, lua_State* state, int mode) {
    FilterResult result;
    if ((mode != 3 && mode != 4 && mode != 5) || api.gettop(state) < 2 ||
        api.type(state, 1) != string_type || api.type(state, 2) != table_type ||
        !api.checkstack(state, 4)) return result;
    std::size_t size = 0;
    const char* name = api.tolstring(state, 1, &size);
    if (!name || size > 64) return result;
    const std::string_view message(name, size);
    const char* os_key;
    if (message == "md.ApiLoginRequest") { result.message = 1; os_key = "PhoneOs"; }
    else if (message == "md.Login") { result.message = 2; os_key = "Phone_Os"; }
    else return result;
    const double os = raw_number(api, state, os_key);
    if (os != 1 && os != 2) return result;
    result.original_os = static_cast<int>(os);
    result.selected_os = result.original_os;
    bool channel_missing=false;
    const double channel = raw_number(api, state, "ChannelID", &channel_missing);
    if (channel >= 0 && channel <= 1000000 && channel == static_cast<int>(channel))
        result.original_channel = static_cast<int>(channel);
    result.selected_channel = result.original_channel;
    // OS-only mode preserves every channel. Combined mode accepts only the
    // official, OPPO, 233 and iOS game build-channel values from official metadata.
    if ((mode == 4 || mode == 5) && !accepted_login_channel(result.original_channel) &&
        !(result.message==2 && channel_missing)) return result;
    if (mode == 5) {
        const int version = raw_version(api, state, "Version");
        // The game merges its saved lobby login into a new terminal request.
        // A cached Version can be 1.0.78 through 1.83.0 while VersionName stays 1.0.77.
        // Both must be known; normalize them together without touching credentials.
        if (!version || (result.message == 1 && !raw_version(api, state, "VersionName"))) return result;
        const int package = raw_package(api, state, "PackageName");
        // Channel clients identify themselves with a separate package name.
        // Missing matches the verified official request. Unknown names stay unchanged.
        if (package < 0) return result;
        result.package_profile = package == 2 || package == 3;
    }
    raw_integer(api, state, os_key, 2);
    result.selected_os = 2;
    if (mode == 4 || mode == 5) { raw_integer(api, state, "ChannelID", 888); result.selected_channel = 888; }
    if (mode == 5) {
        raw_string(api, state, "Version", "1.83.0");
        if (result.message == 1) raw_string(api, state, "VersionName", "1.83.0");
        if (result.package_profile) raw_string(api, state, "PackageName", "com.miniworldroyale.sparkgame");
        // The iOS client reports arm64, an iPhone device name and an iOS version.
        // Android values on a request that claims PhoneOs=iOS are an obvious mismatch.
        if (result.message == 1) raw_string(api, state, "CpuArch", "arm64");
        raw_string(api, state, "DeviceName", "iPhone 18 Pro");
        raw_string(api, state, "OsVersion", "27.0");
        raw_integer(api, state, "SdkType", 5);
        raw_integer(api, state, "SubChannelID", 0);
        raw_string(api, state, "Language", "zh");
        raw_extra_params_model(api, state);
        result.version_profile = true;
    }
    result.applied = true;
    return result;
}
