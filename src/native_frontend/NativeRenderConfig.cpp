#include "NativeRenderConfig.h"

#if defined(__clang__)  // toml11's literal operators, deprecated spelling (GCC has no such warning)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-literal-operator"
#endif
#include "toml.hpp"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <algorithm>
#include <cmath>

namespace native_render_config {
namespace {

bool number(const toml::value& table, const char* key, float& out, std::string& error) {
    if (!table.contains(key)) return true;
    const toml::value& v = table.at(key);
    double d = 0;
    if (v.is_floating()) d = v.as_floating();
    else if (v.is_integer()) d = static_cast<double>(v.as_integer());
    else { error = std::string(key) + " must be a number"; return false; }
    if (!std::isfinite(d)) { error = std::string(key) + " must be finite"; return false; }
    out = static_cast<float>(d);
    return true;
}

bool rgb(const toml::value& table, const char* key, float out[3], std::string& error) {
    if (!table.contains(key)) return true;
    const toml::value& v = table.at(key);
    if (!v.is_array() || v.as_array().size() != 3) { error = std::string(key) + " must be [r, g, b]"; return false; }
    float tmp[3];
    for (int i = 0; i < 3; ++i) {
        const toml::value& e = v.as_array()[static_cast<std::size_t>(i)];
        if (e.is_floating()) tmp[i] = static_cast<float>(e.as_floating());
        else if (e.is_integer()) tmp[i] = static_cast<float>(e.as_integer());
        else { error = std::string(key) + " entries must be numbers"; return false; }
        if (!std::isfinite(tmp[i])) { error = std::string(key) + " entries must be finite"; return false; }
    }
    for (int i = 0; i < 3; ++i) out[i] = tmp[i];
    return true;
}

bool text(const toml::value& table, const char* key, std::string& out, std::string& error) {
    if (!table.contains(key)) return true;
    if (!table.at(key).is_string()) { error = std::string(key) + " must be a string"; return false; }
    out = table.at(key).as_string();
    return true;
}

bool applyBackdrop(const toml::value& root, BackdropSettings& b, std::string& error) {
    if (!root.contains("backdrop")) return true;
    const toml::value& t = root.at("backdrop");
    if (!t.is_table()) { error = "[backdrop] must be a table"; return false; }
    if (t.contains("enabled")) {
        if (!t.at("enabled").is_boolean()) { error = "backdrop.enabled must be true/false"; return false; }
        b.enabled = t.at("enabled").as_boolean();
    }
    if (t.contains("mip")) {
        if (!t.at("mip").is_integer() || t.at("mip").as_integer() < 0 || t.at("mip").as_integer() > 3) {
            error = "backdrop.mip must be 0..3"; return false;
        }
        b.mip = static_cast<std::uint32_t>(t.at("mip").as_integer());
    }
    if (!text(t, "bank", b.bank, error)) return false;
    if (t.contains("modern_liquids")) {
        if (!t.at("modern_liquids").is_boolean()) { error = "backdrop.modern_liquids must be true/false"; return false; }
        b.modernLiquids = t.at("modern_liquids").as_boolean();
    }
    if (t.contains("water_alpha")) {
        const toml::value& v = t.at("water_alpha");
        if (!v.is_floating() && !v.is_integer()) { error = "backdrop.water_alpha must be a number"; return false; }
        b.waterAlpha = std::clamp(float(v.is_floating() ? v.as_floating() : double(v.as_integer())), 0.0f, 1.0f);
    }
    if (t.contains("deep_water_alpha")) {
        const toml::value& v = t.at("deep_water_alpha");
        if (!v.is_floating() && !v.is_integer()) { error = "backdrop.deep_water_alpha must be a number"; return false; }
        b.deepWaterAlpha = std::clamp(float(v.is_floating() ? v.as_floating() : double(v.as_integer())), 0.0f, 1.0f);
    }
    if (!rgb(t, "water_tint", b.waterTint, error) || !rgb(t, "lava_tint", b.lavaTint, error) ||
        !number(t, "lava_glow", b.lavaGlow, error) || !number(t, "water_foam", b.waterFoam, error) ||
        !number(t, "lava_crust", b.lavaCrust, error)) {
        error = "backdrop." + error;
        return false;
    }
    for (const auto& [key, target] : {std::pair<const char*, BackdropTerrain*>{"default_solid", &b.defaultSolid},
                                      std::pair<const char*, BackdropTerrain*>{"default_open", &b.defaultOpen}}) {
        if (!t.contains(key)) continue;
        const toml::value& v = t.at(key);
        if (!v.is_table()) { error = std::string(key) + " must be a table"; return false; }
        if (!text(v, "top", target->top, error) || !text(v, "wall", target->wall, error) ||
            !text(v, "floor", target->floor, error)) return false;
    }
    if (!t.contains("terrain")) return true;
    const toml::value& terrain = t.at("terrain");
    if (!terrain.is_table()) { error = "[backdrop.terrain] must be a table"; return false; }
    for (const auto& [key, value] : terrain.as_table()) {
        int id = -1;
        try { id = std::stoi(key); } catch (...) { id = -1; }
        if (id < 0 || id > 255 || std::to_string(id) != key) {
            error = "backdrop.terrain keys must be terrain ids 0..255, got " + key; return false;
        }
        if (!value.is_table()) { error = "backdrop.terrain." + key + " must be a table"; return false; }
        BackdropTerrain entry = b.terrain.count(id) ? b.terrain[id] : BackdropTerrain{};
        if (!text(value, "top", entry.top, error) || !text(value, "wall", entry.wall, error) ||
            !text(value, "floor", entry.floor, error)) return false;
        for (const char* flag : {"liquid", "emissive"}) {
            if (!value.contains(flag)) continue;
            if (!value.at(flag).is_boolean()) { error = std::string(flag) + " must be true/false"; return false; }
            (std::string(flag) == "liquid" ? entry.liquid : entry.emissive) = value.at(flag).as_boolean();
        }
        if (value.contains("frames")) {
            if (!value.at("frames").is_integer() || value.at("frames").as_integer() < 0 || value.at("frames").as_integer() > 256) {
                error = "frames must be 0..256"; return false;
            }
            entry.frames = std::uint32_t(value.at("frames").as_integer());
        }
        if (value.contains("fps")) {
            const auto& f = value.at("fps");
            if (!f.is_integer() && !f.is_floating()) { error = "fps must be a number"; return false; }
            entry.fps = f.is_integer() ? double(f.as_integer()) : f.as_floating();
        }
        b.terrain[id] = entry;
    }
    return true;
}

bool applyLightColors(const toml::value& root, std::map<int, std::array<float, 3>>& colors, std::string& error) {
    if (!root.contains("lighting") || !root.at("lighting").is_table() ||
        !root.at("lighting").contains("terrain_color")) return true;
    const toml::value& t = root.at("lighting").at("terrain_color");
    if (!t.is_table()) { error = "[lighting.terrain_color] must be a table"; return false; }
    for (const auto& [key, value] : t.as_table()) {
        int id = -1;
        try { id = std::stoi(key); } catch (...) { id = -1; }
        if (id < 0 || id > 255 || std::to_string(id) != key) { error = "terrain_color keys must be terrain ids"; return false; }
        toml::value wrapper(toml::table{{"c", value}});
        float c[3];
        if (!rgb(wrapper, "c", c, error)) { error = "terrain_color." + key + ": " + error; return false; }
        colors[id] = {c[0], c[1], c[2]};
    }
    return true;
}

// [lighting.terrain_radius] / [lighting.terrain_intensity]: one terrain's own light (lava's, water's).
bool applyLightNumbers(const toml::value& root, const char* table, std::map<int, float>& values, std::string& error) {
    if (!root.contains("lighting") || !root.at("lighting").is_table() || !root.at("lighting").contains(table)) return true;
    const toml::value& t = root.at("lighting").at(table);
    if (!t.is_table()) { error = std::string("[lighting.") + table + "] must be a table"; return false; }
    for (const auto& [key, value] : t.as_table()) {
        int id = -1;
        try { id = std::stoi(key); } catch (...) { id = -1; }
        if (id < 0 || id > 255 || std::to_string(id) != key) { error = std::string(table) + " keys must be terrain ids"; return false; }
        toml::value wrapper(toml::table{{"v", value}});
        float v = 0;
        if (!number(wrapper, "v", v, error)) { error = std::string(table) + "." + key + " must be a number"; return false; }
        values[id] = v;
    }
    return true;
}

bool apply(const toml::value& root, dk2::render::LightingParams& p, std::string& error) {
    if (!root.contains("lighting")) return true;
    const toml::value& l = root.at("lighting");
    if (!l.is_table()) { error = "[lighting] must be a table"; return false; }
    if (l.contains("enabled")) {
        if (!l.at("enabled").is_boolean()) { error = "enabled must be true/false"; return false; }
        p.enabled = l.at("enabled").as_boolean();
    }
    if (!rgb(l, "ambient", p.ambient, error) || !rgb(l, "cap_ambient", p.capAmbient, error) ||
        !number(l, "terrain_ambient_scale", p.terrainAmbientScale, error)) return false;
    if (l.contains("keep_hue")) {
        if (!l.at("keep_hue").is_boolean()) { error = "lighting.keep_hue must be true/false"; return false; }
        p.keepHue = l.at("keep_hue").as_boolean();
    }
    if (l.contains("torch")) {
        const toml::value& t = l.at("torch");
        if (!number(t, "intensity", p.torchIntensity, error) || !number(t, "radius", p.torchRadius, error) ||
            !rgb(t, "tint", p.torchTint, error)) return false;
    }
    if (l.contains("terrain")) {
        const toml::value& t = l.at("terrain");
        if (!number(t, "radius", p.terrainRadius, error) || !number(t, "intensity", p.terrainIntensity, error) ||
            !number(t, "color_scale", p.terrainColorScale, error)) return false;
        if (t.contains("shadows")) {
            if (!t.at("shadows").is_boolean()) { error = "lighting.terrain.shadows must be true/false"; return false; }
            p.terrainShadows = t.at("shadows").as_boolean();
        }
    }
    if (l.contains("hand")) {
        const toml::value& h = l.at("hand");
        if (!number(h, "radius", p.handRadius, error) || !number(h, "intensity", p.handIntensity, error) ||
            !number(h, "height", p.handHeight, error) || !rgb(h, "color", p.handColor, error)) return false;
    }
    return true;
}

bool applyFog(const toml::value& root, FogSettings& f, std::string& error) {
    if (!root.contains("fog")) return true;
    const toml::value& t = root.at("fog");
    if (!t.is_table()) { error = "[fog] must be a table"; return false; }
    if (!text(t, "style", f.style, error) || !rgb(t, "color", f.color, error) || !number(t, "opacity", f.opacity, error) ||
        !number(t, "speed", f.speed, error) || !number(t, "scale", f.scale, error) || !number(t, "height", f.height, error) ||
        !number(t, "layers", f.layers, error) || !rgb(t, "glow", f.glow, error) || !rgb(t, "mist", f.mist, error) || !number(t, "wisps", f.wisps, error) || !number(t, "edge", f.edge, error) ||
        !number(t, "depth", f.depth, error))
        return false;
    if (f.style != "original" && f.style != "modern") { error = "fog.style must be \"original\" or \"modern\""; return false; }
    return true;
}

bool applyEffects(const toml::value& root, EffectsSettings& e, std::string& error) {
    if (!root.contains("effects")) return true;
    const toml::value& t = root.at("effects");
    if (!t.is_table()) { error = "[effects] must be a table"; return false; }
    if (t.contains("modern")) {
        if (!t.at("modern").is_boolean()) { error = "effects.modern must be true/false"; return false; }
        e.modern = t.at("modern").as_boolean();
    }
    return true;
}

bool applyCeiling(const toml::value& root, CeilingSettings& c, std::string& error) {
    if (!root.contains("ceiling")) return true;
    const toml::value& t = root.at("ceiling");
    if (!t.is_table()) { error = "[ceiling] must be a table"; return false; }
    if (t.contains("enabled")) {
        if (!t.at("enabled").is_boolean()) { error = "ceiling.enabled must be true/false"; return false; }
        c.enabled = t.at("enabled").as_boolean();
    }
    if (!text(t, "shape", c.shape, error) || !text(t, "texture", c.texture, error) || !number(t, "rise", c.rise, error) ||
        !number(t, "span", c.span, error) || !number(t, "reach", c.reach, error) || !number(t, "repeat", c.repeat, error))
        return false;
    if (c.shape != "original" && c.shape != "vault") { error = "ceiling.shape must be \"original\" or \"vault\""; return false; }
    if (!(c.rise >= 0.0f && c.rise <= 4.0f) || !(c.span >= 0.0f && c.span <= 4.0f)) { error = "ceiling.rise and span must be 0..4 tiles"; return false; }
    if (!(c.reach >= 0.5f && c.reach <= 6.0f)) { error = "ceiling.reach must be 0.5..6 tiles"; return false; }
    return true;
}

bool applyAudio(const toml::value& root, AudioSettings& a, std::string& error) {
    if (!root.contains("audio")) return true;
    const toml::value& t = root.at("audio");
    if (!t.is_table()) { error = "[audio] must be a table"; return false; }
    for (const auto& [key, field] : {std::pair{"volume", &a.volume}, {"speech", &a.speech}, {"effects", &a.effects},
                                     {"music", &a.music}, {"interface", &a.interface}, {"hear_tiles", &a.hearTiles},
                                     {"same_tiles", &a.sameTiles}}) {
        if (!t.contains(key)) continue;
        const toml::value& v = t.at(key);
        if (!v.is_floating() && !v.is_integer()) { error = std::string("audio.") + key + " must be a number"; return false; }
        *field = v.is_floating() ? float(v.as_floating()) : float(v.as_integer());
    }
    if (t.contains("music_track")) {
        if (!t.at("music_track").is_string()) { error = "audio.music_track must be a string"; return false; }
        a.musicTrack = t.at("music_track").as_string();
    }
    return true;
}

}  // namespace

static bool names(const toml::value& t, const char* key, std::vector<std::string>& out, std::string& error) {
    if (!t.contains(key)) return true;
    if (!t.at(key).is_array()) { error = std::string("relief: ") + key + " must be a list of names"; return false; }
    out.clear();
    for (const toml::value& v : t.at(key).as_array()) {
        if (!v.is_string()) { error = std::string("relief: ") + key + " must be a list of names"; return false; }
        out.push_back(v.as_string());
    }
    return true;
}

// [relief]: strength, cavity, gloss, shininess, metal, textures; [[relief.group]]: textures and any of
// those, for its textures (a file's groups replace the ones before).
static bool applyRelief(const toml::value& root, ReliefSettings& r, std::string& error) {
    if (!root.contains("relief")) return true;
    const toml::value& t = root.at("relief");
    if (!t.is_table()) { error = "[relief] must be a table"; return false; }
    if (!number(t, "strength", r.base.strength, error) || !number(t, "cavity", r.base.cavity, error) ||
        !number(t, "gloss", r.base.gloss, error) || !number(t, "shininess", r.base.shininess, error) || !names(t, "textures", r.textures, error))
        return false;
    if (t.contains("metal")) r.base.metal = t.at("metal").as_boolean();
    if (!t.contains("group")) return true;
    if (!t.at("group").is_array()) { error = "[[relief.group]] must be tables"; return false; }
    r.groups.clear();
    for (const toml::value& g : t.at("group").as_array()) {
        if (!g.is_table()) { error = "[[relief.group]] must be tables"; return false; }
        dk2::render::ReliefGroup group;
        if (!names(g, "textures", group.textures, error)) return false;
        const auto optional = [&](const char* key, std::optional<float>& out) {
            float v = 0;
            if (!g.contains(key)) return true;
            if (!number(g, key, v, error)) return false;
            out = v;
            return true;
        };
        if (!optional("strength", group.strength) || !optional("cavity", group.cavity) || !optional("gloss", group.gloss) ||
            !optional("shininess", group.shininess))
            return false;
        if (g.contains("metal")) group.metal = g.at("metal").as_boolean();
        r.groups.push_back(std::move(group));
    }
    return true;
}

// [glow]: enabled, halo, motes, shadows; [glow.creature."Name"]: a creature's (a file sets only the keys it names).
static bool applyGlow(const toml::value& root, GlowSettings& g, std::string& error) {
    if (!root.contains("glow")) return true;
    const toml::value& t = root.at("glow");
    if (!t.is_table()) { error = "[glow] must be a table"; return false; }
    const auto flag = [&](const toml::value& table, const char* key, bool& out) {
        if (!table.contains(key)) return true;
        if (!table.at(key).is_boolean()) { error = std::string("glow: ") + key + " must be true/false"; return false; }
        out = table.at(key).as_boolean();
        return true;
    };
    if (!flag(t, "enabled", g.enabled) || !flag(t, "shadows", g.shadows) || !number(t, "halo", g.halo, error) || !number(t, "motes", g.motes, error))
        return false;
    if (!t.contains("creature")) return true;
    if (!t.at("creature").is_table()) { error = "[glow.creature] must be a table of creatures"; return false; }
    for (const auto& [name, v] : t.at("creature").as_table()) {
        if (!v.is_table()) { error = "glow.creature." + name + " must be a table"; return false; }
        GlowCreature c = g.creatures.count(name) ? g.creatures[name] : GlowCreature{};
        if (!rgb(v, "at", c.at, error) || !rgb(v, "color", c.color, error) || !flag(v, "attached", c.attached) || !flag(v, "shadows", c.shadows) ||
            !number(v, "halo", c.halo, error) || !number(v, "brightness", c.brightness, error) || !number(v, "core", c.core, error) ||
            !number(v, "emissive", c.emissive, error) || !number(v, "reach", c.reach, error) || !text(v, "flicker", c.flicker, error) ||
            !number(v, "rate", c.rate, error) || !number(v, "depth", c.depth, error) || !number(v, "motes", c.motes, error) ||
            !number(v, "mote_life", c.moteLife, error) || !number(v, "mote_rise", c.moteRise, error) || !number(v, "mote_size", c.moteSize, error) ||
            !number(v, "mote_spread", c.moteSpread, error)) {
            error = "glow.creature." + name + ": " + error;
            return false;
        }
        if (!c.flicker.empty() && c.flicker != "steady" && c.flicker != "flame" && c.flicker != "pulse" && c.flicker != "twinkle") {
            error = "glow.creature." + name + ": flicker must be \"steady\", \"flame\", \"pulse\" or \"twinkle\"";
            return false;
        }
        g.creatures[name] = c;
    }
    return true;
}

bool overlay(const char* path, RenderSettings& settings, std::string& error) {
    try {
        const toml::value root = toml::parse(path);
        RenderSettings next = settings;
        if (!apply(root, next.lighting, error) || !applyBackdrop(root, next.backdrop, error) || !applyFog(root, next.fog, error) ||
            !applyEffects(root, next.effects, error) || !applyCeiling(root, next.ceiling, error) || !applyAudio(root, next.audio, error) ||
            !applyLightColors(root, next.terrainLightColor, error) ||
            !applyLightNumbers(root, "terrain_radius", next.terrainLightRadius, error) ||
            !applyLightNumbers(root, "terrain_intensity", next.terrainLightIntensity, error) || !applyRelief(root, next.relief, error) ||
            !applyGlow(root, next.glow, error)) {
            error = std::string(path) + ": " + error;
            return false;
        }
        settings = next;
        return true;
    } catch (const std::exception& e) {
        error = std::string(path) + ": " + e.what();
        return false;
    }
}

}  // namespace native_render_config
