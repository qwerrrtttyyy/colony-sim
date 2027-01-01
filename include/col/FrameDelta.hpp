#pragma once
// ============================================================
// FrameDelta.hpp —— 帧差分协议（算法升级：全量帧 → 增量差分）
//
// 之前每帧推「视口内完整精灵列表 + 三个完整瓦片通道」，约 20KB，
// 其中精灵占 11.7KB 且绝大多数逐帧不变。改为：
//   - 每个会话维护上一帧状态（视口 / 瓦片三通道 / 精灵 key→属性）
//   - 逐帧只发变化的瓦片格（5B）与变化的精灵（12B）
//   - 首帧 / 视口变化 / 重握手 / 丢帧后 resync → 关键帧（全量）
// 前端按 seq 检测丢帧并发 resync，避免差分漂移。
// ============================================================
#include <col/Frame.hpp>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace col {

constexpr uint32_t SPRITE_KEY_AGENT = 0x80000000u;  // agent: KEY | id
constexpr uint32_t SPRITE_KEY_BUILD = 0x20000000u;  // 建筑: KEY | tileIdx
// 精灵差分变长记录：仅坐标变化 9B、删除 5B、完整属性 12B
enum : uint8_t { SPRITE_OP_FULL = 1, SPRITE_OP_REMOVE = 2, SPRITE_OP_POS = 3 };
constexpr size_t SPRITE_POS_REC = 9;
constexpr size_t SPRITE_REMOVE_REC = 5;
constexpr size_t SPRITE_DELTA_REC = 12;   // 完整属性记录（最大长度）
constexpr size_t TILE_DELTA_REC = 5;

// 精灵稳定键：跨帧可追踪同一实体（kind 摆动不算换实体）
uint32_t spriteKey(const Sprite& s);

struct DeltaFrameState {
    bool initialized = false;
    Viewport viewport;
    std::vector<uint8_t> res, ripe, building;
    // 精灵状态按 key 升序保存：每帧用 scratch 排序后做双指针归并，
    // 两次 swap 复用容量，稳态下不再有 unordered_map 的逐节点堆分配。
    std::vector<std::pair<uint32_t, Sprite>> sprites;
    std::vector<std::pair<uint32_t, Sprite>> scratch;
    uint64_t lastSeq = 0;
    void reset() { *this = DeltaFrameState{}; }
};

struct DeltaPacket {
    bool keyframe = false;
    std::string tileDelta;    // base64：每条 5B = idx(u16) res ripe building
    std::string spriteDelta;  // base64：每条 12B = key(u32) x*16 y*16 kind pack flip op
    size_t changedTiles = 0, added = 0, updated = 0, removed = 0;
};

// 计算差分并推进会话状态；返回关键帧标志
DeltaPacket computeDelta(const Frame& f, DeltaFrameState& st);

// 解码（测试与工具用）：把差分记录还原成精灵/瓦片变化列表
struct SpriteDelta { uint32_t key; Sprite sprite; uint8_t op; };  // op=3/2 时 sprite 仅坐标/无效
std::vector<SpriteDelta> decodeSpriteDelta(const std::string& b64);
struct TileDelta { uint16_t idx; uint8_t res, ripe, building; };
std::vector<TileDelta> decodeTileDelta(const std::string& b64);

} // namespace col
