// ============================================================
// FrameDelta.cpp —— 帧差分实现
// ============================================================
#include <col/FrameDelta.hpp>
#include <algorithm>
#include <cstring>

namespace col {

namespace {
void putU16(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 255));
    b.push_back(static_cast<uint8_t>((v >> 8) & 255));
}
void putU32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>((v >> (i * 8)) & 255));
}
uint16_t q16(float v) {
    const int q = static_cast<int>(std::max(0.f, v) * 16.f + 0.5f);
    return static_cast<uint16_t>(std::min<int>(q, 65535));
}
uint8_t packAttr(const Sprite& s) {
    return static_cast<uint8_t>((s.variant & 63) | ((s.overlay & 3) << 6));
}
bool samePos(const Sprite& a, const Sprite& b) {
    return q16(a.x) == q16(b.x) && q16(a.y) == q16(b.y);
}
bool sameAttrs(const Sprite& a, const Sprite& b) {
    return a.kind == b.kind && packAttr(a) == packAttr(b)
        && a.flip == b.flip;   // 含 SPR_FLIP_ELDER，跨入老年时须发一条完整记录
}
using KeySprite = std::pair<uint32_t, Sprite>;
void normalize(std::vector<KeySprite>& v) {
    std::sort(v.begin(), v.end(), [](const KeySprite& a, const KeySprite& b) { return a.first < b.first; });
    v.erase(std::unique(v.begin(), v.end(),
                        [](const KeySprite& a, const KeySprite& b) { return a.first == b.first; }),
            v.end());
}
void emitFull(std::vector<uint8_t>& sb, uint32_t k, const Sprite& s) {
    sb.push_back(SPRITE_OP_FULL);
    putU32(sb, k);
    putU16(sb, q16(s.x)); putU16(sb, q16(s.y));
    sb.push_back(static_cast<uint8_t>(s.kind));
    sb.push_back(packAttr(s));
    sb.push_back(static_cast<uint8_t>((s.flip ? SPR_FLIP_MASK : 0) | (s.flip & SPR_FLIP_ELDER)));
}
}

uint32_t spriteKey(const Sprite& s) {
    const int tx = std::clamp(static_cast<int>(s.x), 0, WORLD_W - 1);
    const int ty = std::clamp(static_cast<int>(s.y), 0, WORLD_H - 1);
    const uint32_t t = static_cast<uint32_t>(ty * WORLD_W + tx);
    if (s.kind == SprKind::Agent) return SPRITE_KEY_AGENT | static_cast<uint32_t>(s.id < 0 ? 0 : s.id);
    if (s.kind == SprKind::Hut || s.kind == SprKind::FireA || s.kind == SprKind::FireB)
        return SPRITE_KEY_BUILD | t;
    return t;   // 资源精灵
}

DeltaPacket computeDelta(const Frame& f, DeltaFrameState& st) {
    DeltaPacket p;
    st.lastSeq = f.seq;
    const size_t n = f.res.size();
    const bool viewChanged = st.viewport.x0 != f.viewport.x0 || st.viewport.y0 != f.viewport.y0
        || st.viewport.x1 != f.viewport.x1 || st.viewport.y1 != f.viewport.y1;
    const bool keyframe = !st.initialized || viewChanged || st.res.size() != n
        || st.ripe.size() != n || st.building.size() != n;
    if (keyframe) {
        p.keyframe = true;
        st.initialized = true;
        st.viewport = f.viewport;
        st.res = f.res; st.ripe = f.ripe; st.building = f.building;
        st.sprites.clear();
        st.sprites.reserve(f.sprites.size() + 16);
        for (const auto& s : f.sprites) st.sprites.emplace_back(spriteKey(s), s);
        normalize(st.sprites);
        p.added = f.sprites.size();
        return p;
    }

    std::vector<uint8_t> tb;
    tb.reserve(64);
    for (size_t i = 0; i < n; ++i) {
        if (f.res[i] == st.res[i] && f.ripe[i] == st.ripe[i] && f.building[i] == st.building[i])
            continue;
        putU16(tb, static_cast<uint32_t>(i));
        tb.push_back(f.res[i]); tb.push_back(f.ripe[i]); tb.push_back(f.building[i]);
        st.res[i] = f.res[i]; st.ripe[i] = f.ripe[i]; st.building[i] = f.building[i];
        ++p.changedTiles;
    }
    p.tileDelta = base64Encode(tb.data(), tb.size());

    // 本帧精灵按 key 排序到复用缓冲，与上一帧状态做一次线性归并。
    // 相较 unordered_map 逐节点分配，稳态下零堆分配且缓存友好。
    auto& cur = st.scratch;
    cur.clear();
    cur.reserve(f.sprites.size() + 16);
    for (const auto& s : f.sprites) cur.emplace_back(spriteKey(s), s);
    normalize(cur);

    const auto& old = st.sprites;
    std::vector<uint8_t> sb;
    sb.reserve(256);
    size_t i = 0, j = 0;
    while (i < cur.size() || j < old.size()) {
        if (j == old.size() || (i < cur.size() && cur[i].first < old[j].first)) {
            emitFull(sb, cur[i].first, cur[i].second);
            ++p.added; ++i; continue;
        }
        if (i == cur.size() || old[j].first < cur[i].first) {
            sb.push_back(SPRITE_OP_REMOVE);
            putU32(sb, old[j].first);
            ++p.removed; ++j; continue;
        }
        const Sprite& s = cur[i].second;
        const Sprite& prev = old[j].second;
        if (!samePos(prev, s) || !sameAttrs(prev, s)) {
            if (sameAttrs(prev, s)) {
                // 位置变化但属性没变（居民逐帧移动，最常见）→ 只发 9B 坐标记录
                sb.push_back(SPRITE_OP_POS);
                putU32(sb, cur[i].first);
                putU16(sb, q16(s.x)); putU16(sb, q16(s.y));
            } else emitFull(sb, cur[i].first, s);
            ++p.updated;
        }
        ++i; ++j;
    }
    p.spriteDelta = base64Encode(sb.data(), sb.size());
    st.sprites.swap(cur);
    return p;
}

// ---------- 解码（测试 / 工具用） ----------
static std::vector<uint8_t> decodeB64Raw(const std::string& b64) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<uint8_t> out;
    uint32_t acc = 0; int bits = 0;
    for (char c : b64) {
        const int v = val(c);
        if (v < 0) break;
        acc = (acc << 6) | static_cast<uint32_t>(v); bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back(static_cast<uint8_t>((acc >> bits) & 255)); }
    }
    return out;
}

std::vector<SpriteDelta> decodeSpriteDelta(const std::string& b64) {
    std::vector<SpriteDelta> out;
    const std::vector<uint8_t> b = decodeB64Raw(b64);
    size_t i = 0;
    while (i < b.size()) {
        const uint8_t op = b[i];
        const size_t len = op == SPRITE_OP_REMOVE ? SPRITE_REMOVE_REC
                         : op == SPRITE_OP_POS    ? SPRITE_POS_REC
                         : op == SPRITE_OP_FULL   ? SPRITE_DELTA_REC : 0;
        if (len == 0 || i + len > b.size()) break;
        const uint8_t* p = b.data() + i;
        SpriteDelta d;
        d.op = op;
        d.key = static_cast<uint32_t>(p[1]) | (static_cast<uint32_t>(p[2]) << 8)
              | (static_cast<uint32_t>(p[3]) << 16) | (static_cast<uint32_t>(p[4]) << 24);
        if (op != SPRITE_OP_REMOVE) {
            d.sprite.x = static_cast<float>(p[5] | (p[6] << 8)) / 16.f;
            d.sprite.y = static_cast<float>(p[7] | (p[8] << 8)) / 16.f;
        }
        if (op == SPRITE_OP_FULL) {
            d.sprite.kind = static_cast<SprKind>(p[9] >= static_cast<uint8_t>(SprKind::COUNT) ? 0 : p[9]);
            d.sprite.variant = static_cast<uint8_t>(p[10] & 63);
            d.sprite.overlay = static_cast<uint8_t>((p[10] >> 6) & 3);
            d.sprite.flip = p[11];
        }
        out.push_back(d);
        i += len;
    }
    return out;
}

std::vector<TileDelta> decodeTileDelta(const std::string& b64) {
    std::vector<TileDelta> out;
    const std::vector<uint8_t> b = decodeB64Raw(b64);
    for (size_t i = 0; i + TILE_DELTA_REC <= b.size(); i += TILE_DELTA_REC) {
        const uint8_t* p = b.data() + i;
        out.push_back(TileDelta{static_cast<uint16_t>(p[0] | (p[1] << 8)), p[2], p[3], p[4]});
    }
    return out;
}

} // namespace col
