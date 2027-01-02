// ============================================================
// ws_protocol.cpp —— WebSocket 协议层回归（RFC 6455 标准向量）
// 只依赖 frontends/net/ws.hpp，不依赖 SDL / socket / 核心库。
// ============================================================
#include "../frontends/net/ws.hpp"
#include <cstdio>
#include <string>

using namespace colony_ws;

static int g_fail = 0;
#define CHECK(name, cond) do { \
    const bool ok_ = (cond); \
    std::printf("%s  %s\n", ok_ ? "PASS" : "FAIL", name); \
    if (!ok_) ++g_fail; \
} while (0)

int main() {
    // 1) RFC 6455 §1.3 标准握手向量
    CHECK("Sec-WebSocket-Accept 标准向量",
          acceptKey("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    CHECK("不同 key 得到不同 accept", acceptKey("AAAAAAAAAAAAAAAAAAAAAA==") != acceptKey("BBBBBBBBBBBBBBBBBBBBBB=="));
    const std::string head =
        "GET /ws HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    CHECK("Upgrade 识别（标准大小写）", isUpgrade(head));
    CHECK("Upgrade 识别（小写头）", isUpgrade("get /ws http/1.1\r\nupgrade: websocket\r\n\r\n"));
    CHECK("非 Upgrade 不误判", !isUpgrade("GET / HTTP/1.1\r\nHost: x\r\n\r\n"));
    CHECK("头部取值大小写不敏感", headerValue(head, "sec-websocket-key") == "dGhlIHNhbXBsZSBub25jZQ==");
    CHECK("缺失头返回空", headerValue(head, "X-Nope").empty());
    const std::string resp = upgradeResponse(head);
    CHECK("101 响应含 Upgrade 与正确 Accept",
          resp.find("HTTP/1.1 101") == 0 && resp.find("Upgrade: websocket") != std::string::npos
          && resp.find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos);
    CHECK("缺少 key 时拒绝升级", upgradeResponse("GET /ws HTTP/1.1\r\n\r\n").empty());

    // 2) 服务端帧编码（不 masked）
    {
        const std::string f = encode(Text, "Hello");
        CHECK("短帧头 (FIN|opcode, len)", f.size() == 7 && static_cast<uint8_t>(f[0]) == 0x81
              && static_cast<uint8_t>(f[1]) == 5 && f.substr(2) == "Hello");
        const std::string mid(200, 'x');
        const std::string m = encode(Text, mid);
        CHECK("126 长度帧", m.size() == 204 && static_cast<uint8_t>(m[1]) == 126
              && static_cast<uint8_t>(m[2]) == 0 && static_cast<uint8_t>(m[3]) == 200);
        const std::string big(70000, 'y');
        const std::string b = encode(Text, big);
        CHECK("127 长度帧", b.size() == 70010 && static_cast<uint8_t>(b[1]) == 127);
    }

    // 3) 客户端帧解析（必须 masked）
    {
        // 构造 masked text "Hi"：mask = 0x01 0x02 0x03 0x04
        std::string raw;
        raw += static_cast<char>(0x81);
        raw += static_cast<char>(0x82);
        const uint8_t mk[4] = {1, 2, 3, 4};
        raw.append(reinterpret_cast<const char*>(mk), 4);
        raw += static_cast<char>('H' ^ mk[0]);
        raw += static_cast<char>('i' ^ mk[1]);
        Message m; size_t used = 0;
        CHECK("masked text 帧解析", parse(raw, m, used) == 1 && m.opcode == Text
              && m.fin && m.payload == "Hi" && used == 8 && raw.empty());
    }
    {
        // 未 masked 的数据帧应被拒绝（RFC 要求客户端→服务端必须 mask）
        std::string raw = "\x81\x01" "A";
        Message m; size_t used = 0;
        CHECK("未 masked 数据帧被拒", parse(raw, m, used) == -1);
    }
    {
        // 数据不足返回 0，不消耗
        std::string raw = "\x81";
        Message m; size_t used = 0;
        CHECK("半包头等待更多数据", parse(raw, m, used) == 0 && used == 0);
        raw += "\x82\x01\x02\x03\x04";
        raw += static_cast<char>('H' ^ 1);
        CHECK("补齐后仍等待", parse(raw, m, used) == 0);
        raw += static_cast<char>('i' ^ 2);
        CHECK("完整后解析成功", parse(raw, m, used) == 1 && m.payload == "Hi");
    }
    {
        // 超大帧拒绝
        std::string raw = "\x82\x7f";
        for (int i = 0; i < 8; ++i) raw += static_cast<char>(0);
        raw.back() = static_cast<char>(0x01);   // 长度 = 1? 用高位构造更直接
        Message m; size_t used = 0;
        const int rc = parse(raw, m, used);
        CHECK("64 位长度帧不崩溃", rc == 0 || rc == -1);
    }
    {
        // 分片：起始 text(fin=0) + continuation(fin=1)
        auto mkframe = [](bool fin, uint8_t op, const std::string& p) {
            std::string o;
            o += static_cast<char>((fin ? 0x80 : 0) | op);
            o += static_cast<char>(0x80 | p.size());
            const uint8_t mk[4] = {0x10, 0x20, 0x30, 0x40};
            o.append(reinterpret_cast<const char*>(mk), 4);
            for (size_t i = 0; i < p.size(); ++i) o += static_cast<char>(p[i] ^ mk[i & 3]);
            return o;
        };
        std::string raw = mkframe(false, Text, "abc") + mkframe(true, Continuation, "de");
        Message a, b; size_t u1 = 0, u2 = 0;
        CHECK("分片起始帧", parse(raw, a, u1) == 1 && a.opcode == Text && !a.fin);
        CHECK("分片结束帧", parse(raw, b, u2) == 1 && b.opcode == Continuation && b.fin);
        CHECK("分片内容可拼接", a.payload + b.payload == "abcde" && raw.empty());
    }
    {
        // ping 帧
        std::string raw = "\x89\x80\x01\x02\x03\x04";
        Message m; size_t used = 0;
        CHECK("ping 控制帧解析", parse(raw, m, used) == 1 && m.opcode == Ping && m.fin);
        CHECK("pong 编码", static_cast<uint8_t>(encode(Pong, "x")[0]) == 0x8A);
    }
    {
        // 多个帧粘包：一次收两个 masked 帧
        auto mk = [](const std::string& p) {
            std::string o = "\x81";
            o += static_cast<char>(0x80 | p.size());
            const uint8_t k[4] = {1,1,1,1};
            o.append(reinterpret_cast<const char*>(k), 4);
            for (char c : p) o += static_cast<char>(c ^ 1);
            return o;
        };
        std::string raw = mk("A") + mk("B");
        Message a, b; size_t u = 0;
        CHECK("粘包第一帧", parse(raw, a, u) == 1 && a.payload == "A");
        CHECK("粘包第二帧", parse(raw, b, u) == 1 && b.payload == "B" && raw.empty());
    }

    // 4) 稳定性加固：协议边界与批量消费
    {
        const uint8_t mk[4] = {1, 2, 3, 4};
        auto maskedFrame = [&](uint8_t op, bool fin, const std::string& p) {
            std::string o;
            o += static_cast<char>((fin ? 0x80 : 0) | op);
            o += static_cast<char>(0x80 | p.size());
            o.append(reinterpret_cast<const char*>(mk), 4);
            for (size_t i = 0; i < p.size(); ++i)
                o += static_cast<char>(static_cast<uint8_t>(p[i]) ^ mk[i & 3]);
            return o;
        };
        {
            // 控制帧用扩展长度声明 126 字节：RFC 6455 上限 125，必须拒绝
            std::string raw = "\x89\xfe\x00\x7e";
            Message m; size_t used = 0;
            CHECK("超 125 字节的控制帧被拒", parse(raw, m, used) == -1);
        }
        {
            std::string raw = "\x83\x80";   // 保留 opcode 3
            raw.append(reinterpret_cast<const char*>(mk), 4);
            Message m; size_t used = 0;
            CHECK("保留 opcode 被拒", parse(raw, m, used) == -1);
        }
        {
            std::string raw = "\x89\x80\x01\x02\x03\x04";
            raw[1] = 0x00;                // 未 masked 控制帧
            Message m; size_t used = 0;
            CHECK("未 mask 的控制帧被拒", parse(raw, m, used) == -1);
        }
        {
            std::string raw;
            raw += static_cast<char>(0x82);
            raw += static_cast<char>(0x7f);
            const uint8_t lenBytes[8] = {0x80, 0, 0, 0, 0, 0, 0, 1};
            raw.append(reinterpret_cast<const char*>(lenBytes), sizeof(lenBytes));
            Message m; size_t used = 0;
            CHECK("64 位长度最高位置位被拒", parse(raw, m, used) == -1);
        }
        {
            // offset / eraseConsumed=false：一次缓冲连续解多帧，末尾统一擦除
            const std::string f1 = maskedFrame(Text, true, "A");
            const std::string f2 = maskedFrame(Text, true, "BC");
            std::string raw = f1 + f2;
            Message a, b; size_t u1 = 0, u2 = 0;
            const int r1 = parse(raw, a, u1, 0, false);
            const int r2 = parse(raw, b, u2, u1, false);
            CHECK("批量消费首帧", r1 == 1 && a.payload == "A" && u1 == f1.size());
            CHECK("批量消费次帧", r2 == 1 && b.payload == "BC" && u2 == f2.size());
            CHECK("批量消费不提前改写缓冲", raw == f1 + f2);
            CHECK("批量消费偏移量精确", u1 + u2 == raw.size());
        }
    }

    std::printf("\n%s（失败 %d 项）\n", g_fail ? "存在失败" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
