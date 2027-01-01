#pragma once
// ============================================================
// ws.hpp —— 零依赖 WebSocket 服务端协议层（RFC 6455 子集）
//
// 只做服务端需要的最小实现：
//   - HTTP Upgrade 握手（SHA1 + base64 的 Sec-WebSocket-Accept）
//   - 客户端帧解析（必须 masked，支持 7/16/64 位长度与分片累积）
//   - 服务端帧编码（不 masked，text / ping / pong / close）
//   - ping→pong、close 处理
// 不含 TLS、不含扩展、不含压缩（wss 由反向代理负责）。
// ============================================================
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace colony_ws {

inline const char* GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

// ---------- SHA1（RFC 3174） ----------
inline std::string sha1Raw(const std::string& s) {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::vector<uint8_t> m(s.begin(), s.end());
    const uint64_t bits = static_cast<uint64_t>(m.size()) * 8;
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 7; i >= 0; --i) m.push_back(static_cast<uint8_t>((bits >> (i * 8)) & 255));
    for (size_t off = 0; off < m.size(); off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (static_cast<uint32_t>(m[off + i * 4]) << 24)
                 | (static_cast<uint32_t>(m[off + i * 4 + 1]) << 16)
                 | (static_cast<uint32_t>(m[off + i * 4 + 2]) << 8)
                 |  m[off + i * 4 + 3];
        for (int i = 16; i < 80; ++i) {
            const uint32_t v = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
            w[i] = (v << 1) | (v >> 31);
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d;             k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else             { f = b ^ c ^ d;             k = 0xCA62C1D6u; }
            const uint32_t t = ((a << 5) | (a >> 27)) + f + e + k + w[i];
            e = d; d = c; c = (b << 30) | (b >> 2); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::string out(20, '\0');
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = static_cast<char>((h[i] >> (24 - j * 8)) & 255);
    return out;
}

inline std::string base64(const uint8_t* p, size_t n) {
    static constexpr char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    o.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (static_cast<uint32_t>(p[i]) << 16)
            | (i + 1 < n ? static_cast<uint32_t>(p[i + 1]) << 8 : 0)
            | (i + 2 < n ? static_cast<uint32_t>(p[i + 2]) : 0);
        o += T[(v >> 18) & 63];
        o += T[(v >> 12) & 63];
        o += (i + 1 < n) ? T[(v >> 6) & 63] : '=';
        o += (i + 2 < n) ? T[v & 63] : '=';
    }
    return o;
}

inline std::string acceptKey(const std::string& key) {
    const std::string raw = sha1Raw(key + GUID);
    return base64(reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
}

// HTTP 头字段名/值大小写不敏感：Node undici、浏览器实现写法不一致
inline std::string lowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

inline bool isUpgrade(const std::string& head) {
    return lowerAscii(head).find("upgrade: websocket") != std::string::npos;
}

inline std::string headerValue(const std::string& head, const char* key) {
    const std::string low = lowerAscii(head);
    const std::string pat = lowerAscii(std::string(key) + ":");
    const size_t p = low.find(pat);
    if (p == std::string::npos) return "";
    size_t a = p + pat.size(), b = head.find("\r\n", a);
    if (b == std::string::npos) return "";
    while (a < b && head[a] == ' ') ++a;
    while (b > a && (head[b - 1] == '\r' || head[b - 1] == ' ')) --b;
    return head.substr(a, b - a);
}

inline std::string upgradeResponse(const std::string& head) {
    const std::string key = headerValue(head, "Sec-WebSocket-Key");
    if (key.empty()) return "";
    return "HTTP/1.1 101 Switching Protocols\r\n"
           "Upgrade: websocket\r\nConnection: Upgrade\r\n"
           "Sec-WebSocket-Accept: " + acceptKey(key) + "\r\n"
           "Cache-Control: no-store\r\n\r\n";
}

// ---------- 帧编解码 ----------
enum Op : uint8_t { Continuation = 0, Text = 1, Binary = 2, Close = 8, Ping = 9, Pong = 10 };

struct Message {
    uint8_t opcode = 0;
    bool fin = true;
    std::string payload;
};

// 从读缓冲中尽量解析出完整消息；返回 0 表示数据不足，-1 表示协议错误（应关闭）
// consumed 返回本次消耗的字节数
inline int parse(std::string& buf, Message& out, size_t& consumed) {
    consumed = 0;
    if (buf.size() < 2) return 0;
    const uint8_t b0 = static_cast<uint8_t>(buf[0]);
    const uint8_t b1 = static_cast<uint8_t>(buf[1]);
    const bool fin = (b0 & 0x80) != 0;
    const uint8_t op = b0 & 0x0F;
    if (op >= 8 && !fin) return -1;   // RFC 6455 §5.4：控制帧不得分片
    const bool masked = (b1 & 0x80) != 0;   // RFC: 客户端→服务端必须 masked
    uint64_t len = b1 & 0x7F;
    size_t off = 2;
    if (len == 126) {
        if (buf.size() < off + 2) return 0;
        len = (static_cast<uint64_t>(static_cast<uint8_t>(buf[off])) << 8)
            | static_cast<uint8_t>(buf[off + 1]);
        off += 2;
    } else if (len == 127) {
        if (buf.size() < off + 8) return 0;
        len = 0;
        for (int i = 0; i < 8; ++i) len = (len << 8) | static_cast<uint8_t>(buf[off + i]);
        off += 8;
        if (len & (1ull << 63)) return -1;   // 最高位必须为 0
    }
    const size_t maskOff = off;
    if (masked) off += 4;
    if (len > 16ull * 1024 * 1024) return -1;  // 拒绝超大帧
    const size_t total = off + static_cast<size_t>(len);
    if (buf.size() < total) return 0;
    out.payload.assign(buf.data() + off, static_cast<size_t>(len));
    if (masked) {
        const uint8_t* mk = reinterpret_cast<const uint8_t*>(buf.data() + maskOff);
        for (size_t i = 0; i < out.payload.size(); ++i)
            out.payload[i] = static_cast<char>(static_cast<uint8_t>(out.payload[i]) ^ mk[i & 3]);
    } else if (op != Close && op != Ping && op != Pong) {
        return -1;  // 数据帧未 masked 一律拒绝；控制帧放宽（无 payload 风险）
    }
    out.opcode = op;
    out.fin = fin;
    buf.erase(0, total);
    consumed = total;
    return 1;
}

// 服务端→客户端：不 masked，单帧 FIN
inline std::string encode(uint8_t opcode, const std::string& payload) {
    std::string o;
    const size_t n = payload.size();
    o += static_cast<char>(0x80 | opcode);
    if (n < 126) o += static_cast<char>(n);
    else if (n <= 65535) {
        o += static_cast<char>(126);
        o += static_cast<char>((n >> 8) & 255);
        o += static_cast<char>(n & 255);
    } else {
        o += static_cast<char>(127);
        for (int i = 7; i >= 0; --i) o += static_cast<char>((static_cast<uint64_t>(n) >> (i * 8)) & 255);
    }
    o += payload;
    return o;
}

} // namespace colony_ws
