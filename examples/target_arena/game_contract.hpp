#pragma once

#include <cstdint>

namespace kt_ext {

// 靶子射击游戏与注入 DLL 之间的纯内存契约（无导出符号，DLL 通过扫描模块特征码定位）
// 16 字节特征字面量：
//   "KT_GAME_" (4B 54 5F 47 41 4D 45 5F)
//   "WRLD"     (57 52 4C 44 -> 扫描时使用 ?? 通配符)
//   "_02\0"    (5F 30 32 00)
inline constexpr char kWorldPattern[] = "4B 54 5F 47 41 4D 45 5F ?? ?? ?? ?? 5F 30 32 00";

inline constexpr char kWorldSignatureBytes[16] = {
    'K', 'T', '_', 'G', 'A', 'M', 'E', '_',
    'W', 'R', 'L', 'D',
    '_', '0', '2', '\0'
};

struct IGameLogic {
    virtual void Tick(float dt) = 0;                            // VTable Slot 0
    virtual void FireShot(float aim_px_x, float aim_px_y) = 0;  // VTable Slot 1
};

struct SimTarget {
    float x{0.0f};      // 物理像素左上 X
    float y{0.0f};      // 物理像素左上 Y
    float w{44.0f};     // 物理像素宽
    float h{44.0f};     // 物理像素高
    float vx{0.0f};     // X 速度 (px/s)
    float vy{0.0f};     // Y 速度 (px/s)
    float phase{0.0f};  // 飞行摆动相位
    int32_t hp{1};
    int32_t max_hp{1};
    uint8_t color_r{255};
    uint8_t color_g{110};
    uint8_t color_b{80};
    uint8_t alive{1};
    float respawn_timer{0.0f};
    char name[20]{};
};

struct GameWorld {
    char magic[16]{};            // kWorldSignatureBytes
    uint32_t version{2};
    uint32_t target_count{0};    // <= 24
    IGameLogic* logic{nullptr};  // VTable Slot 0 = Tick, Slot 1 = FireShot
    void* game_hwnd{nullptr};
    uint32_t width{1280};        // 物理像素宽
    uint32_t height{720};        // 物理像素高

    // 射击训练准星与弹药状态（物理像素坐标系）
    float aim_x{640.0f};
    float aim_y{360.0f};
    int32_t ammo{12};
    int32_t max_ammo{12};
    uint32_t infinite_ammo{0};   // 1 = 无限子弹已锁定
    uint32_t aimbot_locked{0};   // 1 = 当前帧被自瞄锁定目标
    int32_t locked_index{-1};    // 当前自瞄锁定的飞行目标索引 (-1 表示无)
    float reload_timer{0.0f};    // 换弹倒计时 (秒)
    float hit_flash_timer{0.0f}; // 命中闪烁计时 (秒)
    uint32_t shots_fired{0};
    uint32_t shots_hit{0};
    uint32_t score{0};
    uint64_t frame_counter{0};
    SimTarget targets[24]{};
};

} // namespace kt_ext
