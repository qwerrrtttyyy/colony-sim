#pragma once
/* ============================================================
 * capi.h —— 嵌入宿主 / 离线工具使用的稳定 C ABI（整体编译 WASM 的备选入口）
 *
 * 只暴露「初始化 / 推进 / 取帧 JSON / 推命令 / 销毁」，
 * 内部实现完全躲在核心库后面。前后端结构主路径不走这里，而是 HTTP API。
 * ============================================================ */
#ifdef __cplusplus
extern "C" {
#endif

/* 返回 1 成功，0 失败。frontend 传 "web"；seed=0 表示用时间种子 */
int  col_init(int seed, int agents, const char* frontend);
/* 推进 n 个固定步长 tick */
void col_tick(int n);
/* 返回当前帧快照 JSON（静态缓冲，下次 col_tick/col_frame_json 前有效） */
const char* col_frame_json(void);
/* 推送一条命令；type 对应 col::Cmd 的整数值 */
void col_push_command(int type, float a, float b, int i, int j, int k);
/* 便捷封装 */
void col_set_view(float camX, float camY, int zoom, int halfW, int halfH);
void col_select(float tx, float ty);
void col_pan(float dx, float dy);
void col_zoom(int dir);
/* 已注册前端列表："web:FrameJson:...|sdl:Pixels:..." */
const char* col_frontend_names(void);
void col_shutdown(void);

#ifdef __cplusplus
}
#endif
