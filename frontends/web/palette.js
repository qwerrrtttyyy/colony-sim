// 与 C++ 核心保持一致的展示常量与调色板
export const TILE_W = 32, TILE_H = 16, ELEV_PX = 6;

// 线协议版本：与 C++ 的 FRAME_PROTOCOL_VERSION / "colony/2" 对齐
export const COLONY_PROTOCOL = 'colony/2';
export const COLONY_FRAME_VERSION = 2;

// Biome: DeepWater, Water, Sand, Grass, Forest, Hill, Mountain, Snow
export const BIOME = [
  '#1c3f74', '#2f6cb8', '#d9c47e', '#5da23f',
  '#4d8c33', '#82904e', '#8e8e96', '#e9eff3'
];
export const MINIMAP = [
  0x16305c, 0x2a5fa8, 0xd0b870, 0x55923a,
  0x3f7a2c, 0x7a8648, 0x8a8a92, 0xe8eef2
];

// SprKind → 尺寸 / 名称
export const SPR = [
  { w: 22, h: 28, name: 'treeA' },
  { w: 22, h: 28, name: 'treeB' },
  { w: 16, h: 12, name: 'bushRipe' },
  { w: 16, h: 12, name: 'bushEmpty' },
  { w: 16, h: 11, name: 'stone' },
  { w: 28, h: 26, name: 'hut' },
  { w: 16, h: 14, name: 'fireA' },
  { w: 16, h: 14, name: 'fireB' },
  { w: 10, h: 16, name: 'agent' }
];

export const SHIRTS = [
  '#c0392b', '#2e86c1', '#27ae60', '#f39c12',
  '#8e44ad', '#16a085', '#d35400', '#7f8c8d'
];
export const SKINS = ['#e8b48c', '#c68e5e', '#8d5a3a'];

// flip 字节复用位（与 C++ SPR_FLIP_MASK / SPR_FLIP_ELDER 对齐）
export const SPR_FLIP_MASK = 0x01, SPR_FLIP_ELDER = 0x04, SPR_FLIP_LEADER = 0x08, SPR_FLIP_STEWARD = 0x10;

// 8 种居民外观模型：由 agent look 派生，与核心 variant = model*6 + facing*2 + frame 对应。
// build 决定体型，hair/hat/gear 决定发型、帽饰与随身装备；老年叠加白发 / 胡须 / 拐杖。
export const MODELS = [
  { shirt: SHIRTS[0], skin: SKINS[0], bodyW: 6, bodyH: 6, headDy: 0, hair: 'short', hat: 'none',   gear: 'belt' },
  { shirt: SHIRTS[1], skin: SKINS[1], bodyW: 8, bodyH: 6, headDy: 1, hair: 'curl',  hat: 'none',   gear: 'pack' },
  { shirt: SHIRTS[2], skin: SKINS[2], bodyW: 5, bodyH: 7, headDy: -1, hair: 'long', hat: 'none',   gear: 'cape' },
  { shirt: SHIRTS[3], skin: SKINS[0], bodyW: 7, bodyH: 5, headDy: 1, hair: 'short', hat: 'brim',  gear: 'none' },
  { shirt: SHIRTS[4], skin: SKINS[1], bodyW: 6, bodyH: 6, headDy: 0, hair: 'bun',   hat: 'none',   gear: 'apron' },
  { shirt: SHIRTS[5], skin: SKINS[2], bodyW: 6, bodyH: 6, headDy: 0, hair: 'short', hat: 'hood',  gear: 'satchel' },
  { shirt: SHIRTS[6], skin: SKINS[0], bodyW: 8, bodyH: 6, headDy: 1, hair: 'bald',  hat: 'cap',    gear: 'belt' },
  { shirt: SHIRTS[7], skin: SKINS[1], bodyW: 6, bodyH: 7, headDy: -1, hair: 'curl', hat: 'scarf', gear: 'pack' }
];

// col::Cmd 的整数值（与 include/col/Frame.hpp 一一对应）
export const CMD = Object.freeze({
  None: 0, Pause: 1, Speed1: 2, Speed2: 3, Speed4: 4,
  Save: 5, Load: 6, NewWorld: 7, ZoomIn: 8, ZoomOut: 9,
  Pan: 10, PanPixels: 11, Select: 12, Follow: 13,
  ToggleHelp: 14, ToggleDebug: 15, Screenshot: 16, Escape: 17,
  SetViewport: 18, Tick: 19, FoundColony: 20, FocusColony: 21,
  SetRegime: 22, SetNameStyle: 23
});

export function decodeB64(str) {
  const bin = atob(str);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

// 深/浅色调整，模拟程序化像素噪点
export function shade(hex, k) {
  const n = parseInt(hex.slice(1), 16);
  const r = Math.min(255, Math.round(((n >> 16) & 255) * k));
  const g = Math.min(255, Math.round(((n >> 8) & 255) * k));
  const b = Math.min(255, Math.round((n & 255) * k));
  return `rgb(${r},${g},${b})`;
}
