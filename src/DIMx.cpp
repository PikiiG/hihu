#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

// Penting: Include imgui.h SEBELUM reshade.hpp agar fungsi ImGui ter-hook otomatis oleh ReShade
#include <imgui.h>
#include <reshade.hpp>

#include <Windows.h>
#include <dxgi.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "dxgi.lib")

// Metadata Add-on yang terbaca di tab Add-ons ReShade
extern "C" __declspec(dllexport) const char *NAME = "DIMx";
extern "C" __declspec(dllexport) const char *DESCRIPTION = "DIMx Version 1.0.0 - Upscaler, Tree, Sidewalk & Road Surface Overhaul";

namespace
{
    struct TreePreset
    {
        const char *name;
        int r, g, b;
    };

    constexpr std::array<const char *, 15> kGpuProfiles = {
        "GTX 1000 series",
        "GTX 1600 series",
        "RTX 2000 series",
        "RTX 3000 series (Low)",
        "RTX 3000 series",      // Default index 4 -> 5 / 15
        "RTX 4000 series",
        "RTX 5000 series",
        "RX 5000 series",
        "RX 6000 series",
        "RX 7000 series",
        "RX 9000 series",
        "Intel Arc A-Series",
        "Intel Arc B-Series",
        "Integrated / Laptop GPU",
        "Auto / Custom Profile"
    };

    constexpr std::array<TreePreset, 10> kTreePresets = {{
        { "Dense Green",    90,  160, 60  }, // 1 / 10
        { "Sakura",         247, 205, 216 }, // 2 / 10
        { "Autumn Maple",   212, 124, 41  }, // 3 / 10
        { "Golden Birch",   242, 201, 76  }, // 4 / 10
        { "Emerald Pine",   46,  125, 68  }, // 5 / 10
        { "Deep Forest",    38,  98,  52  }, // 6 / 10
        { "Olive Sunburst", 175, 184, 82  }, // 7 / 10
        { "Cedar Amber",    186, 112, 48  }, // 8 / 10
        { "Crimson Autumn", 218, 72,  42  }, // 9 / 10
        { "Birch",          220, 217, 63  }  // 10 / 10
    }};

    constexpr std::array<const char *, 10> kTreeStyleNames = {
        kTreePresets[0].name,
        kTreePresets[1].name,
        kTreePresets[2].name,
        kTreePresets[3].name,
        kTreePresets[4].name,
        kTreePresets[5].name,
        kTreePresets[6].name,
        kTreePresets[7].name,
        kTreePresets[8].name,
        kTreePresets[9].name
    };

    constexpr std::array<const char *, 2> kLeafQualities = {
        "2K",
        "4K" // Default index 1 -> 2 / 2
    };

    constexpr std::array<const char *, 10> kSidewalkStyles = {
        "Concrete Slab",     // 1 / 10
        "Brushed Concrete",  // 2 / 10
        "Exposed Aggregate", // 3 / 10
        "Washed Aggregate",  // 4 / 10
        "Zigzag Pavers",     // 5 / 10
        "Basketweave",       // 6 / 10
        "Herringbone Brick", // 7 / 10
        "Granite Tile",      // 8 / 10
        "Cobblestone",       // 9 / 10
        "Hex Pavers"         // 10 / 10
    };

    constexpr std::array<const char *, 10> kRoadStyles = {
        "Fresh Asphalt",        // 1 / 10
        "Worn Asphalt",         // 2 / 10
        "Coarse Asphalt",       // 3 / 10
        "Dark Dense Asphalt",   // 4 / 10
        "Weathered Tarmac",     // 5 / 10
        "Chipseal",             // 6 / 10
        "Smooth Concrete",      // 7 / 10
        "Brushed Concrete",     // 8 / 10
        "Aggregate Concrete",   // 9 / 10
        "Stone Mastic Asphalt"  // 10 / 10
    };

    struct DimxState
    {
        bool upscaler_enabled = true;
        int gpu_profile_idx = 4;
        float sharpness = 0.35f;

        bool reshade_effects_enabled = true;
        int effect_point = 1;
        float effect_point_strength = 1.0f;
        bool show_tune_popup = false;

        bool tree_enabled = true;
        int tree_style_idx = 9;
        int leaf_rgb[3] = { 220, 217, 63 };
        int leaf_quality_idx = 1;

        bool sidewalk_enabled = true;
        int sidewalk_style_idx = 0;
        int sidewalk_darkness = 0;

        bool road_enabled = true;
        int road_style_idx = 0;
        int road_darkness = 100;

        bool dirty_trees = true;
        bool dirty_sidewalks = true;
        bool dirty_roads = true;
    } g_state;

    std::string g_hw_info_line;

    enum class SurfaceCategory
    {
        Unknown = 0,
        TreeFoliage,
        Sidewalk,
        Road
    };

    struct TrackedTexture
    {
        reshade::api::resource resource = { 0 };
        uint32_t width = 0;
        uint32_t height = 0;
        reshade::api::format format = reshade::api::format::unknown;
        SurfaceCategory category = SurfaceCategory::Unknown;
        std::vector<uint8_t> original_rgba;
    };

    std::mutex g_tex_mutex;
    std::unordered_map<uint64_t, TrackedTexture> g_tracked_textures;
    std::unordered_map<uint32_t, SurfaceCategory> g_known_hashes;

    std::string get_cpu_name()
    {
        int cpu_info[4] = { -1 };
        char brand[0x40] = {};
        __cpuid(cpu_info, 0x80000000);
        unsigned int max_ext = static_cast<unsigned int>(cpu_info[0]);
        if (max_ext >= 0x80000004)
        {
            __cpuid(reinterpret_cast<int *>(brand), 0x80000002);
            __cpuid(reinterpret_cast<int *>(brand + 16), 0x80000003);
            __cpuid(reinterpret_cast<int *>(brand + 32), 0x80000004);
        }
        std::string res(brand);
        size_t first = res.find_first_not_of(' ');
        size_t last = res.find_last_not_of(' ');
        if (first != std::string::npos && last != std::string::npos)
            return res.substr(first, last - first + 1);
        return "Unknown Processor";
    }

    std::string get_gpu_name()
    {
        IDXGIFactory *factory = nullptr;
        if (SUCCEEDED(CreateDXGIFactory(__uuidof(IDXGIFactory), reinterpret_cast<void **>(&factory))))
        {
            IDXGIAdapter *adapter = nullptr;
            if (SUCCEEDED(factory->EnumAdapters(0, &adapter)))
            {
                DXGI_ADAPTER_DESC desc = {};
                if (SUCCEEDED(adapter->GetDesc(&desc)))
                {
                    char buf[128] = {};
                    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, buf, sizeof(buf), nullptr, nullptr);
                    adapter->Release();
                    factory->Release();
                    return std::string(buf);
                }
                adapter->Release();
            }
            factory->Release();
        }
        return "Unknown GPU";
    }

    uint64_t get_ram_gb()
    {
        MEMORYSTATUSEX mem = {};
        mem.dwLength = sizeof(mem);
        if (GlobalMemoryStatusEx(&mem))
        {
            return static_cast<uint64_t>(std::round(static_cast<double>(mem.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0)));
        }
        return 16;
    }

    void init_hardware_string()
    {
        std::string cpu = get_cpu_name();
        std::string gpu = get_gpu_name();

        char buffer[512] = {};
        std::snprintf(
            buffer,
            sizeof(buffer),
            "CPU: %s | GPU: %s | RAM: %llu GB",
            cpu.c_str(),
            gpu.c_str(),
            static_cast<unsigned long long>(get_ram_gb()));
        g_hw_info_line = buffer;

        if (gpu.find("RTX 50") != std::string::npos) g_state.gpu_profile_idx = 6;
        else if (gpu.find("RTX 40") != std::string::npos) g_state.gpu_profile_idx = 5;
        else if (gpu.find("RTX 30") != std::string::npos) g_state.gpu_profile_idx = 4;
        else if (gpu.find("RTX 20") != std::string::npos) g_state.gpu_profile_idx = 2;
        else if (gpu.find("GTX 16") != std::string::npos) g_state.gpu_profile_idx = 1;
        else if (gpu.find("GTX 10") != std::string::npos) g_state.gpu_profile_idx = 0;
        else if (gpu.find("RX 9") != std::string::npos) g_state.gpu_profile_idx = 10;
        else if (gpu.find("RX 7") != std::string::npos) g_state.gpu_profile_idx = 9;
        else if (gpu.find("RX 6") != std::string::npos) g_state.gpu_profile_idx = 8;
        else if (gpu.find("RX 5") != std::string::npos) g_state.gpu_profile_idx = 7;
        else if (gpu.find("Arc B") != std::string::npos) g_state.gpu_profile_idx = 12;
        else if (gpu.find("Arc A") != std::string::npos) g_state.gpu_profile_idx = 11;
    }

    void save_config()
    {
        reshade::set_config_value(nullptr, "DIMx", "UpscalerEnabled", g_state.upscaler_enabled);
        reshade::set_config_value(nullptr, "DIMx", "GpuProfileIdx", g_state.gpu_profile_idx);
        reshade::set_config_value(nullptr, "DIMx", "Sharpness", g_state.sharpness);
        reshade::set_config_value(nullptr, "DIMx", "ReShadeEffectsEnabled", g_state.reshade_effects_enabled);
        reshade::set_config_value(nullptr, "DIMx", "EffectPoint", g_state.effect_point);
        reshade::set_config_value(nullptr, "DIMx", "EffectPointStrength", g_state.effect_point_strength);

        reshade::set_config_value(nullptr, "DIMx", "TreeEnabled", g_state.tree_enabled);
        reshade::set_config_value(nullptr, "DIMx", "TreeStyleIdx", g_state.tree_style_idx);
        reshade::set_config_value(nullptr, "DIMx", "LeafR", g_state.leaf_rgb[0]);
        reshade::set_config_value(nullptr, "DIMx", "LeafG", g_state.leaf_rgb[1]);
        reshade::set_config_value(nullptr, "DIMx", "LeafB", g_state.leaf_rgb[2]);
        reshade::set_config_value(nullptr, "DIMx", "LeafQualityIdx", g_state.leaf_quality_idx);

        reshade::set_config_value(nullptr, "DIMx", "SidewalkEnabled", g_state.sidewalk_enabled);
        reshade::set_config_value(nullptr, "DIMx", "SidewalkStyleIdx", g_state.sidewalk_style_idx);
        reshade::set_config_value(nullptr, "DIMx", "SidewalkDarkness", g_state.sidewalk_darkness);

        reshade::set_config_value(nullptr, "DIMx", "RoadEnabled", g_state.road_enabled);
        reshade::set_config_value(nullptr, "DIMx", "RoadStyleIdx", g_state.road_style_idx);
        reshade::set_config_value(nullptr, "DIMx", "RoadDarkness", g_state.road_darkness);
    }

    void load_config()
    {
        reshade::get_config_value(nullptr, "DIMx", "UpscalerEnabled", g_state.upscaler_enabled);
        reshade::get_config_value(nullptr, "DIMx", "GpuProfileIdx", g_state.gpu_profile_idx);
        reshade::get_config_value(nullptr, "DIMx", "Sharpness", g_state.sharpness);
        reshade::get_config_value(nullptr, "DIMx", "ReShadeEffectsEnabled", g_state.reshade_effects_enabled);
        reshade::get_config_value(nullptr, "DIMx", "EffectPoint", g_state.effect_point);
        reshade::get_config_value(nullptr, "DIMx", "EffectPointStrength", g_state.effect_point_strength);

        reshade::get_config_value(nullptr, "DIMx", "TreeEnabled", g_state.tree_enabled);
        reshade::get_config_value(nullptr, "DIMx", "TreeStyleIdx", g_state.tree_style_idx);
        reshade::get_config_value(nullptr, "DIMx", "LeafR", g_state.leaf_rgb[0]);
        reshade::get_config_value(nullptr, "DIMx", "LeafG", g_state.leaf_rgb[1]);
        reshade::get_config_value(nullptr, "DIMx", "LeafB", g_state.leaf_rgb[2]);
        reshade::get_config_value(nullptr, "DIMx", "LeafQualityIdx", g_state.leaf_quality_idx);

        reshade::get_config_value(nullptr, "DIMx", "SidewalkEnabled", g_state.sidewalk_enabled);
        reshade::get_config_value(nullptr, "DIMx", "SidewalkStyleIdx", g_state.sidewalk_style_idx);
        reshade::get_config_value(nullptr, "DIMx", "SidewalkDarkness", g_state.sidewalk_darkness);

        reshade::get_config_value(nullptr, "DIMx", "RoadEnabled", g_state.road_enabled);
        reshade::get_config_value(nullptr, "DIMx", "RoadStyleIdx", g_state.road_style_idx);
        reshade::get_config_value(nullptr, "DIMx", "RoadDarkness", g_state.road_darkness);

        g_state.gpu_profile_idx = std::clamp(g_state.gpu_profile_idx, 0, static_cast<int>(kGpuProfiles.size()) - 1);
        g_state.tree_style_idx = std::clamp(g_state.tree_style_idx, 0, static_cast<int>(kTreePresets.size()) - 1);
        g_state.leaf_quality_idx = std::clamp(g_state.leaf_quality_idx, 0, static_cast<int>(kLeafQualities.size()) - 1);
        g_state.sidewalk_style_idx = std::clamp(g_state.sidewalk_style_idx, 0, static_cast<int>(kSidewalkStyles.size()) - 1);
        g_state.road_style_idx = std::clamp(g_state.road_style_idx, 0, static_cast<int>(kRoadStyles.size()) - 1);
        g_state.sidewalk_darkness = std::clamp(g_state.sidewalk_darkness, 0, 200);
        g_state.road_darkness = std::clamp(g_state.road_darkness, 0, 200);
    }

    uint32_t fnv1a_hash(const uint8_t *data, size_t size)
    {
        uint32_t hash = 2166136261u;
        for (size_t i = 0; i < size; ++i)
        {
            hash ^= data[i];
            hash *= 16777619u;
        }
        return hash;
    }

    void load_texture_hashes()
    {
        std::ifstream file("DIMx_hashes.ini");
        if (!file.is_open())
            return;

        std::string line;
        while (std::getline(file, line))
        {
            if (line.empty() || line[0] == ';' || line[0] == '#')
                continue;
            size_t eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            uint32_t hash = static_cast<uint32_t>(std::strtoul(line.substr(0, eq).c_str(), nullptr, 0));
            std::string type = line.substr(eq + 1);
            if (type.find("tree") != std::string::npos)
                g_known_hashes[hash] = SurfaceCategory::TreeFoliage;
            else if (type.find("sidewalk") != std::string::npos)
                g_known_hashes[hash] = SurfaceCategory::Sidewalk;
            else if (type.find("road") != std::string::npos)
                g_known_hashes[hash] = SurfaceCategory::Road;
        }
    }

    inline uint8_t apply_darkness_curve(uint8_t value, int darkness_pct)
    {
        float norm = static_cast<float>(value) / 255.0f;
        if (darkness_pct < 100)
        {
            float t = static_cast<float>(100 - darkness_pct) / 100.0f;
            float washed = norm * (1.0f - 0.45f * t) + 0.55f * t;
            return static_cast<uint8_t>(std::clamp(washed * 255.0f, 0.0f, 255.0f));
        }
        else if (darkness_pct > 100)
        {
            float t = static_cast<float>(darkness_pct - 100) / 100.0f;
            float factor = 1.0f - 0.96f * t;
            return static_cast<uint8_t>(std::clamp(norm * factor * 255.0f, 0.0f, 255.0f));
        }
        return value;
    }

    void generate_stylized_surface(
        const TrackedTexture &tex,
        std::vector<uint8_t> &out_rgba)
    {
        const uint32_t w = tex.width;
        const uint32_t h = tex.height;
        out_rgba.resize(static_cast<size_t>(w) * h * 4);

        const float quality_detail = (g_state.leaf_quality_idx == 1) ? 1.15f : 0.85f;

        for (uint32_t y = 0; y < h; ++y)
        {
            for (uint32_t x = 0; x < w; ++x)
            {
                const size_t idx = (static_cast<size_t>(y) * w + x) * 4;
                uint8_t orig_r = idx < tex.original_rgba.size() ? tex.original_rgba[idx + 0] : 128;
                uint8_t orig_g = idx < tex.original_rgba.size() ? tex.original_rgba[idx + 1] : 128;
                uint8_t orig_b = idx < tex.original_rgba.size() ? tex.original_rgba[idx + 2] : 128;
                uint8_t orig_a = idx < tex.original_rgba.size() ? tex.original_rgba[idx + 3] : 255;

                uint32_t n = (x * 374761393u + y * 668265263u) ^ (x * y);
                n = (n ^ (n >> 13)) * 1274126177u;
                float grain = ((n & 0xFF) / 255.0f) - 0.5f;

                if (tex.category == SurfaceCategory::TreeFoliage)
                {
                    if (!g_state.tree_enabled)
                    {
                        out_rgba[idx + 0] = orig_r;
                        out_rgba[idx + 1] = orig_g;
                        out_rgba[idx + 2] = orig_b;
                        out_rgba[idx + 3] = orig_a;
                        continue;
                    }

                    float lum = (0.299f * orig_r + 0.587f * orig_g + 0.114f * orig_b) / 255.0f;
                    lum = std::clamp(lum * 1.25f + grain * 0.12f * quality_detail, 0.15f, 1.15f);

                    out_rgba[idx + 0] = static_cast<uint8_t>(std::clamp(g_state.leaf_rgb[0] * lum, 0.0f, 255.0f));
                    out_rgba[idx + 1] = static_cast<uint8_t>(std::clamp(g_state.leaf_rgb[1] * lum, 0.0f, 255.0f));
                    out_rgba[idx + 2] = static_cast<uint8_t>(std::clamp(g_state.leaf_rgb[2] * lum, 0.0f, 255.0f));
                    out_rgba[idx + 3] = orig_a;
                }
                else if (tex.category == SurfaceCategory::Sidewalk)
                {
                    if (!g_state.sidewalk_enabled)
                    {
                        out_rgba[idx + 0] = orig_r;
                        out_rgba[idx + 1] = orig_g;
                        out_rgba[idx + 2] = orig_b;
                        out_rgba[idx + 3] = orig_a;
                        continue;
                    }

                    float base = 155.0f + grain * (14.0f + g_state.sidewalk_style_idx * 2.5f);
                    switch (g_state.sidewalk_style_idx)
                    {
                    case 0:
                        if ((x % 64 == 0) || (y % 64 == 0)) base *= 0.72f;
                        break;
                    case 1:
                        base += std::sin(static_cast<float>(y) * 0.8f) * 6.0f;
                        break;
                    case 4:
                        if (((x + (y / 8) * 4) % 16 == 0) || (y % 8 == 0)) base *= 0.68f;
                        break;
                    case 5:
                        if ((x % 24 == 0) || (y % 24 == 0)) base *= 0.70f;
                        break;
                    case 8:
                        if (((x + ((y / 16) % 2) * 8) % 16 < 2) || (y % 16 < 2)) base *= 0.60f;
                        break;
                    case 9:
                    {
                        int hx = static_cast<int>(x) % 24;
                        int hy = static_cast<int>(y) % 20;
                        if (hx == 0 || hy == 0 || std::abs(hx - 12) + std::abs(hy - 10) == 10)
                            base *= 0.65f;
                        break;
                    }
                    default:
                        if ((x % 32 == 0) || (y % 32 == 0)) base *= 0.78f;
                        break;
                    }

                    uint8_t c = static_cast<uint8_t>(std::clamp(base, 0.0f, 255.0f));
                    uint8_t final_c = apply_darkness_curve(c, g_state.sidewalk_darkness);
                    out_rgba[idx + 0] = final_c;
                    out_rgba[idx + 1] = final_c;
                    out_rgba[idx + 2] = static_cast<uint8_t>((std::min)(255, static_cast<int>(final_c) + 2));
                    out_rgba[idx + 3] = orig_a;
                }
                else if (tex.category == SurfaceCategory::Road)
                {
                    if (!g_state.road_enabled)
                    {
                        out_rgba[idx + 0] = orig_r;
                        out_rgba[idx + 1] = orig_g;
                        out_rgba[idx + 2] = orig_b;
                        out_rgba[idx + 3] = orig_a;
                        continue;
                    }

                    float roughness = 16.0f + g_state.road_style_idx * 3.5f;
                    float base_tone = (g_state.road_style_idx >= 6) ? 138.0f : 72.0f;
                    if (g_state.road_style_idx == 0) base_tone = 52.0f;
                    if (g_state.road_style_idx == 3) base_tone = 44.0f;

                    float val = base_tone + grain * roughness;
                    uint8_t c = static_cast<uint8_t>(std::clamp(val, 0.0f, 255.0f));
                    uint8_t final_c = apply_darkness_curve(c, g_state.road_darkness);

                    out_rgba[idx + 0] = final_c;
                    out_rgba[idx + 1] = final_c;
                    out_rgba[idx + 2] = final_c;
                    out_rgba[idx + 3] = orig_a;
                }
            }
        }
    }

    bool on_create_resource(
        reshade::api::device *,
        reshade::api::resource_desc &desc,
        reshade::api::subresource_data *initial_data,
        reshade::api::resource_usage)
    {
        if (desc.type == reshade::api::resource_type::texture_2d &&
            initial_data != nullptr &&
            desc.heap == reshade::api::memory_heap::gpu_only &&
            desc.texture.width >= 128 && desc.texture.height >= 128)
        {
            desc.usage |= reshade::api::resource_usage::copy_dest;
            return true;
        }
        return false;
    }

    void on_init_resource(
        reshade::api::device *,
        const reshade::api::resource_desc &desc,
        const reshade::api::subresource_data *initial_data,
        reshade::api::resource_usage,
        reshade::api::resource resource)
    {
        if (desc.type != reshade::api::resource_type::texture_2d || initial_data == nullptr || initial_data->data == nullptr)
            return;

        if (desc.texture.format != reshade::api::format::r8g8b8a8_unorm &&
            desc.texture.format != reshade::api::format::r8g8b8a8_unorm_srgb &&
            desc.texture.format != reshade::api::format::b8g8r8a8_unorm &&
            desc.texture.format != reshade::api::format::b8g8r8a8_unorm_srgb)
            return;

        if (desc.texture.width < 128 || desc.texture.height < 128)
            return;

        const size_t byte_size = static_cast<size_t>(desc.texture.width) * desc.texture.height * 4;
        const uint8_t *raw_ptr = static_cast<const uint8_t *>(initial_data->data);
        const uint32_t hash = fnv1a_hash(raw_ptr, (std::min)<size_t>(byte_size, 65536));

        SurfaceCategory cat = SurfaceCategory::Unknown;
        auto it = g_known_hashes.find(hash);
        if (it != g_known_hashes.end())
        {
            cat = it->second;
        }
        else
        {
            uint64_t sum_r = 0, sum_g = 0, sum_b = 0, transparent_px = 0;
            const size_t pixel_count = static_cast<size_t>(desc.texture.width) * desc.texture.height;
            for (size_t i = 0; i < pixel_count; ++i)
            {
                sum_r += raw_ptr[i * 4 + 0];
                sum_g += raw_ptr[i * 4 + 1];
                sum_b += raw_ptr[i * 4 + 2];
                if (raw_ptr[i * 4 + 3] < 200)
                    ++transparent_px;
            }
            double avg_r = static_cast<double>(sum_r) / pixel_count;
            double avg_g = static_cast<double>(sum_g) / pixel_count;
            double avg_b = static_cast<double>(sum_b) / pixel_count;

            if (transparent_px > pixel_count / 10 && avg_g > avg_r * 1.05)
                cat = SurfaceCategory::TreeFoliage;
            else if (std::abs(avg_r - avg_g) < 12.0 && std::abs(avg_g - avg_b) < 12.0)
                cat = (avg_r < 95.0) ? SurfaceCategory::Road : SurfaceCategory::Sidewalk;
        }

        if (cat == SurfaceCategory::Unknown)
            return;

        TrackedTexture tracked;
        tracked.resource = resource;
        tracked.width = desc.texture.width;
        tracked.height = desc.texture.height;
        tracked.format = desc.texture.format;
        tracked.category = cat;
        tracked.original_rgba.assign(raw_ptr, raw_ptr + byte_size);

        {
            std::lock_guard<std::mutex> lock(g_tex_mutex);
            g_tracked_textures[resource.handle] = std::move(tracked);
        }

        if (cat == SurfaceCategory::TreeFoliage) g_state.dirty_trees = true;
        if (cat == SurfaceCategory::Sidewalk) g_state.dirty_sidewalks = true;
        if (cat == SurfaceCategory::Road) g_state.dirty_roads = true;
    }

    void on_destroy_resource(reshade::api::device *, reshade::api::resource resource)
    {
        std::lock_guard<std::mutex> lock(g_tex_mutex);
        g_tracked_textures.erase(resource.handle);
    }

    void on_reshade_begin_effects(
        reshade::api::effect_runtime *runtime,
        reshade::api::command_list *,
        reshade::api::resource_view,
        reshade::api::resource_view)
    {
        runtime->set_effects_state(g_state.reshade_effects_enabled);

        runtime->enumerate_uniform_variables(nullptr, [](reshade::api::effect_runtime *rt, reshade::api::effect_uniform_variable var) {
            char name[128] = {};
            size_t name_size = sizeof(name);
            rt->get_uniform_variable_name(var, name, &name_size);
            if (std::strcmp(name, "DIMx_UpscalerEnabled") == 0)
                rt->set_uniform_value_bool(var, g_state.upscaler_enabled);
            else if (std::strcmp(name, "DIMx_Sharpness") == 0)
                rt->set_uniform_value_float(var, g_state.sharpness);
            else if (std::strcmp(name, "DIMx_GpuTier") == 0)
                rt->set_uniform_value_int(var, g_state.gpu_profile_idx);
            else if (std::strcmp(name, "DIMx_EffectStrength") == 0)
                rt->set_uniform_value_float(var, g_state.effect_point_strength);
        });

        if (!g_state.dirty_trees && !g_state.dirty_sidewalks && !g_state.dirty_roads)
            return;

        reshade::api::device *device = runtime->get_device();
        if (device == nullptr)
            return;

        std::lock_guard<std::mutex> lock(g_tex_mutex);
        std::vector<uint8_t> processed_rgba;

        for (auto &[handle, tex] : g_tracked_textures)
        {
            bool should_update =
                (tex.category == SurfaceCategory::TreeFoliage && g_state.dirty_trees) ||
                (tex.category == SurfaceCategory::Sidewalk && g_state.dirty_sidewalks) ||
                (tex.category == SurfaceCategory::Road && g_state.dirty_roads);

            if (!should_update)
                continue;

            generate_stylized_surface(tex, processed_rgba);

            reshade::api::subresource_data subdata = {};
            subdata.data = processed_rgba.data();
            subdata.row_pitch = tex.width * 4;
            subdata.slice_pitch = tex.width * tex.height * 4;

            device->update_texture_region(subdata, tex.resource, 0, nullptr);
        }

        g_state.dirty_trees = false;
        g_state.dirty_sidewalks = false;
        g_state.dirty_roads = false;
    }

    void draw_darkness_tooltip()
    {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted("0% = washed out, 100% = the surface as it is, 200% = near black.");
            ImGui::TextUnformatted("Applied instantly.");
            ImGui::EndTooltip();
        }
    }

    template <size_t N>
    bool draw_selector_with_arrows(
        const char *label,
        int &current_idx,
        const std::array<const char *, N> &items)
    {
        bool changed = false;
        const float label_width = 135.0f;

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(label_width);

        ImGui::PushID(label);
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::BeginCombo("##combo", items[current_idx]))
        {
            for (int i = 0; i < static_cast<int>(N); ++i)
            {
                bool is_selected = (current_idx == i);
                if (ImGui::Selectable(items[i], is_selected))
                {
                    current_idx = i;
                    changed = true;
                }
                if (is_selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::ArrowButton("##left", ImGuiDir_Left))
        {
            current_idx = (current_idx - 1 + static_cast<int>(N)) % static_cast<int>(N);
            changed = true;
        }

        ImGui::SameLine(0.0f, 3.0f);
        if (ImGui::ArrowButton("##right", ImGuiDir_Right))
        {
            current_idx = (current_idx + 1) % static_cast<int>(N);
            changed = true;
        }

        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextDisabled("%d / %zu", current_idx + 1, N);
        ImGui::PopID();

        return changed;
    }

    void draw_dimx_overlay(reshade::api::effect_runtime *)
    {
        ImGui::PushStyleColor(ImGuiCol_CheckMark, ImVec4(0.24f, 0.56f, 0.96f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0.22f, 0.52f, 0.92f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0.30f, 0.62f, 1.00f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.35f, 0.58f, 0.85f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.48f, 0.80f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.16f, 0.38f, 0.68f, 1.00f));

        const char *ver_text = "DIMx Version 1.0.0";
        float ver_width = ImGui::CalcTextSize(ver_text).x;
        float avail_w = ImGui::GetContentRegionAvail().x;
        if (avail_w > ver_width)
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_w - ver_width);
        ImGui::TextDisabled("%s", ver_text);

        ImGui::TextDisabled("%s", g_hw_info_line.c_str());
        ImGui::Separator();
        ImGui::Spacing();

        bool config_changed = false;
        const float label_width = 135.0f;

        if (ImGui::Checkbox("Enable Upscaler.DIMx", &g_state.upscaler_enabled))
            config_changed = true;

        ImGui::BeginDisabled(!g_state.upscaler_enabled);
        if (draw_selector_with_arrows("Graphics card", g_state.gpu_profile_idx, kGpuProfiles))
            config_changed = true;

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Sharpness");
        ImGui::SameLine(label_width);
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderFloat("##sharpness", &g_state.sharpness, 0.0f, 1.0f, ""))
            config_changed = true;
        ImGui::EndDisabled();

        ImGui::Spacing();

        if (ImGui::Checkbox("ReShade Effects", &g_state.reshade_effects_enabled))
            config_changed = true;

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Effect point");
        ImGui::SameLine(label_width);
        ImGui::SetNextItemWidth(32.0f);
        if (ImGui::DragInt("##effect_pt", &g_state.effect_point, 0.1f, 1, 10, "%d"))
            config_changed = true;

        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::Button("+##add_ep", ImVec2(24.0f, 0.0f)))
        {
            g_state.effect_point = (g_state.effect_point % 10) + 1;
            config_changed = true;
        }

        ImGui::SameLine(0.0f, 6.0f);
        if (ImGui::Button("Tune"))
            g_state.show_tune_popup = !g_state.show_tune_popup;

        if (g_state.show_tune_popup)
        {
            ImGui::Indent(label_width);
            ImGui::TextDisabled("Effect Point #%d Intensity", g_state.effect_point);
            ImGui::SetNextItemWidth(180.0f);
            if (ImGui::SliderFloat("##ep_strength", &g_state.effect_point_strength, 0.0f, 2.0f, "%.2f"))
                config_changed = true;
            ImGui::Unindent(label_width);
        }

        ImGui::Spacing();

        if (ImGui::Checkbox("Tree form", &g_state.tree_enabled))
        {
            g_state.dirty_trees = true;
            config_changed = true;
        }

        ImGui::BeginDisabled(!g_state.tree_enabled);
        if (draw_selector_with_arrows("Tree style", g_state.tree_style_idx, kTreeStyleNames))
        {
            const auto &preset = kTreePresets[g_state.tree_style_idx];
            g_state.leaf_rgb[0] = preset.r;
            g_state.leaf_rgb[1] = preset.g;
            g_state.leaf_rgb[2] = preset.b;
            g_state.dirty_trees = true;
            config_changed = true;
        }

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Leaf colour");
        ImGui::SameLine(label_width);

        ImGui::TextUnformatted("R");
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::SetNextItemWidth(38.0f);
        if (ImGui::DragInt("##leaf_r", &g_state.leaf_rgb[0], 1.0f, 0, 255, "%d"))
        {
            g_state.dirty_trees = true;
            config_changed = true;
        }

        ImGui::SameLine(0.0f, 6.0f);
        ImGui::TextUnformatted("G");
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::SetNextItemWidth(38.0f);
        if (ImGui::DragInt("##leaf_g", &g_state.leaf_rgb[1], 1.0f, 0, 255, "%d"))
        {
            g_state.dirty_trees = true;
            config_changed = true;
        }

        ImGui::SameLine(0.0f, 6.0f);
        ImGui::TextUnformatted("B");
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::SetNextItemWidth(38.0f);
        if (ImGui::DragInt("##leaf_b", &g_state.leaf_rgb[2], 1.0f, 0, 255, "%d"))
        {
            g_state.dirty_trees = true;
            config_changed = true;
        }

        ImGui::SameLine(0.0f, 8.0f);
        if (ImGui::Button("Reset##leaf_reset"))
        {
            const auto &preset = kTreePresets[g_state.tree_style_idx];
            g_state.leaf_rgb[0] = preset.r;
            g_state.leaf_rgb[1] = preset.g;
            g_state.leaf_rgb[2] = preset.b;
            g_state.dirty_trees = true;
            config_changed = true;
        }

        if (draw_selector_with_arrows("Leaf quality", g_state.leaf_quality_idx, kLeafQualities))
        {
            g_state.dirty_trees = true;
            config_changed = true;
        }
        ImGui::EndDisabled();

        ImGui::Spacing();

        if (ImGui::Checkbox("Sidewalk form", &g_state.sidewalk_enabled))
        {
            g_state.dirty_sidewalks = true;
            config_changed = true;
        }

        ImGui::BeginDisabled(!g_state.sidewalk_enabled);
        if (draw_selector_with_arrows("Sidewalk style", g_state.sidewalk_style_idx, kSidewalkStyles))
        {
            g_state.dirty_sidewalks = true;
            config_changed = true;
        }

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Darkness");
        ImGui::SameLine(label_width);
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderInt("##sidewalk_darkness", &g_state.sidewalk_darkness, 0, 200, "%d%%"))
        {
            g_state.dirty_sidewalks = true;
            config_changed = true;
        }
        draw_darkness_tooltip();
        ImGui::EndDisabled();

        ImGui::Spacing();

        if (ImGui::Checkbox("Road form", &g_state.road_enabled))
        {
            g_state.dirty_roads = true;
            config_changed = true;
        }

        ImGui::BeginDisabled(!g_state.road_enabled);
        if (draw_selector_with_arrows("Road style", g_state.road_style_idx, kRoadStyles))
        {
            g_state.dirty_roads = true;
            config_changed = true;
        }

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Darkness");
        ImGui::SameLine(label_width);
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::SliderInt("##road_darkness", &g_state.road_darkness, 0, 200, "%d%%"))
        {
            g_state.dirty_roads = true;
            config_changed = true;
        }
        draw_darkness_tooltip();
        ImGui::EndDisabled();

        ImGui::PopStyleColor(6);

        if (config_changed)
            save_config();
    }
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD fdwReason, LPVOID)
{
    switch (fdwReason)
    {
    case DLL_PROCESS_ATTACH:
        if (!reshade::register_addon(hModule))
            return FALSE;

        init_hardware_string();
        load_config();
        load_texture_hashes();

        reshade::register_overlay("DIMx", draw_dimx_overlay);
        reshade::register_event<reshade::addon_event::create_resource>(on_create_resource);
        reshade::register_event<reshade::addon_event::init_resource>(on_init_resource);
        reshade::register_event<reshade::addon_event::destroy_resource>(on_destroy_resource);
        reshade::register_event<reshade::addon_event::reshade_begin_effects>(on_reshade_begin_effects);
        break;

    case DLL_PROCESS_DETACH:
        reshade::unregister_overlay("DIMx", draw_dimx_overlay);
        reshade::unregister_event<reshade::addon_event::create_resource>(on_create_resource);
        reshade::unregister_event<reshade::addon_event::init_resource>(on_init_resource);
        reshade::unregister_event<reshade::addon_event::destroy_resource>(on_destroy_resource);
        reshade::unregister_event<reshade::addon_event::reshade_begin_effects>(on_reshade_begin_effects);
        reshade::unregister_addon(hModule);
        break;
    }
    return TRUE;
}
