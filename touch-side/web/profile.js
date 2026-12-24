// 網頁版的鍵位模型和按鍵名稱，與 android-app 的 Profile.java、Keys.java 一致。
// 二進位格式見 common/mapper/profile.c；改格式時三處一起改，再跑 tests/run.sh。
(function (root) {
  'use strict';
  const HOLD = 1, TOGGLE = 2, SWIPE = 3, MENU = 4, BAG = 5, MAX_NODES = 40;   // BAG：背包，(x,y) 打開、(x2,y2) 關閉
  // 按住類按鍵按下後的動作，和韌體的 NF_* 旗標對應；預設落點半徑（遊戲畫面像素）；連點最短間隔
  const MODE_HOLD = 0, MODE_TAP_PRESS = 1, MODE_REPEAT = 2, MODE_TAP_RELEASE = 3, RADIUS = 5, REPEAT_MIN = 45;
  const TAP_HOLD_DEFAULT = 200;
  const SIZE = .054;                                   // 按鍵圈預設半徑，相對螢幕短邊；只用來對準，不寫入板子
  // APP 用 32 位 float 計算，這裡照樣捨入，兩邊寫出的位元組才會完全相同
  const F = Math.fround, round = v => Math.floor(v + .5);

  // ------------------------------------------------------------ 按鍵名稱
  const KEYS = new Map();
  ['左鍵', '右鍵', '中鍵', '側鍵後', '側鍵前', '滾輪上', '滾輪下'].forEach((s, i) => KEYS.set(0xF0 + i, s));
  for (let i = 0; i < 26; i++) KEYS.set(0x04 + i, String.fromCharCode(65 + i));
  for (let i = 0; i < 10; i++) KEYS.set(0x1E + i, String((i + 1) % 10));
  ['Enter', 'Esc', '退格', 'Tab', '空格', '-', '=', '[', ']', '\\', '#', ';', "'", '`', ',', '.', '/', 'Caps']
    .forEach((s, i) => KEYS.set(0x28 + i, s));
  for (let i = 0; i < 12; i++) KEYS.set(0x3A + i, 'F' + (i + 1));
  ['Ins', 'Home', 'PgUp', 'Del', 'End', 'PgDn', '→', '←', '↓', '↑'].forEach((s, i) => KEYS.set(0x49 + i, s));
  ['左Ctrl', '左Shift', '左Alt', '左Win', '右Ctrl', '右Shift', '右Alt', '右Win'].forEach((s, i) => KEYS.set(0xE0 + i, s));

  const range = (...r) => { const o = []; for (let i = 0; i < r.length; i += 2) for (let c = r[i]; c <= r[i + 1]; c++) o.push(c); return o; };
  const GROUPS = [
    ['鼠標', range(0xF0, 0xF6)],
    ['常用', [0x2C, 0x2B, 0x28, 0x29, 0xE0, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0x39, 0x2A]],
    ['字母', range(0x04, 0x1D)],
    ['數字', range(0x1E, 0x27)],
    ['符號', range(0x2D, 0x38)],
    ['功能與方向', range(0x3A, 0x45, 0x49, 0x52)],
  ];
  const keyName = c => !c ? '未設定' : KEYS.get(c) || '0x' + c.toString(16).toUpperCase().padStart(2, '0');

  // 電腦鍵盤 KeyboardEvent.code -> HID usage（在電腦瀏覽器上直接按鍵綁定）
  const CODES = {};
  for (let i = 0; i < 26; i++) CODES['Key' + String.fromCharCode(65 + i)] = 0x04 + i;
  for (let i = 0; i < 10; i++) CODES['Digit' + ((i + 1) % 10)] = 0x1E + i;
  ['Enter', 'Escape', 'Backspace', 'Tab', 'Space', 'Minus', 'Equal', 'BracketLeft', 'BracketRight', 'Backslash', 'IntlHash',
    'Semicolon', 'Quote', 'Backquote', 'Comma', 'Period', 'Slash', 'CapsLock'].forEach((s, i) => CODES[s] = 0x28 + i);
  for (let i = 0; i < 12; i++) CODES['F' + (i + 1)] = 0x3A + i;
  ['Insert', 'Home', 'PageUp', 'Delete', 'End', 'PageDown', 'ArrowRight', 'ArrowLeft', 'ArrowDown', 'ArrowUp'].forEach((s, i) => CODES[s] = 0x49 + i);
  ['ControlLeft', 'ShiftLeft', 'AltLeft', 'MetaLeft', 'ControlRight', 'ShiftRight', 'AltRight', 'MetaRight'].forEach((s, i) => CODES[s] = 0xE0 + i);

  // ------------------------------------------------------------ 鍵位
  function node(type, code, x, y) {
    const k = { type, code, x, y, x2: Math.min(1, F(F(x) + F(.1))), y2: y, size: SIZE, menuR: .2, menuSens: 1,
                mode: MODE_HOLD, holdMs: 0, repeatMs: 100, radius: RADIUS, bagHold: false, stopRun: false };
    if (type === MENU) Object.assign(k, { menuOrigin: 'center', menuX: .5, menuY: .5, menuCursor: false });
    return k;
  }

  const defaultLook = ios => ios ? 1 : 0;

  function blank() {
    return {
      rotation: 1, screenW: 2400, screenH: 1080,
      toggleCode: 0x35, cursorHold: false, cursorX: .5, cursorY: .5, cursorSens: 1, sprintAngle: 45, touchMs: 0,
      cursorDoubleOn: false, cursorDoubleCode: CODES.KeyF,
      joyOn: true, lookOn: true, joyCodes: [0x1A, 0x04, 0x16, 0x07],
      joyX: .17, joyY: .72, joyR: .14, sprintOn: false, sprintReach: 2.8, sprintSize: 0, sprintToggle: false,
      joyRangeOn: false, joyRangeX: .04, joyRangeY: .38, joyRangeW: .3, joyRangeH: .58,
      lookX: .48, lookY: .12, lookW: .34, lookH: .62, sensX: 1, sensY: 1, lookMode: defaultLook(false),
      nodes: [],
    };
  }

  function defaults() {
    const p = blank();
    p.nodes.push(node(HOLD, 0xF0, .88, .62), node(HOLD, 0xF1, .80, .40), node(HOLD, 0x2C, .93, .80),
                 node(HOLD, 0x06, .84, .90), node(HOLD, 0x15, .74, .88));
    return p;
  }

  // 游標靈敏度寫入板子的 6 位元：0 = 1 倍，其他 = 2^((v-32)/16) 倍。和 Profile.java、profile.c 相同
  const cursorSensCode = s => { const v = Math.max(1, Math.min(63, round(F(32 + 16 * F(Math.log(s) / Math.log(2)))))); return v === 32 ? 0 : v; };
  const cursorSensOf = v => v === 0 ? 1 : F(Math.pow(2, (v - 32) / 16));
  const snapCursorSens = s => cursorSensOf(cursorSensCode(s));
  const sprintY = p => Math.max(0, p.joyY - p.joyR * p.sprintReach);
  // 奔跑鈕的半徑（占畫面高）：sprintSize 0 = 跟著輪盤。只用來對準，不在二進位裡
  const sprintR = p => p.sprintSize > 0 ? p.sprintSize : p.joyR * .49;
  // 改輪盤大小：奔跑鈕的位置和大小都不跟著變
  function setJoyR(p, r) {
    const sy = p.joyY - p.joyR * p.sprintReach;
    if (p.sprintOn && !p.sprintSize) p.sprintSize = sprintR(p);
    p.joyR = r;
    if (p.sprintOn) p.sprintReach = Math.max(1.1, Math.min(8, (p.joyY - sy) / p.joyR));
  }
  // 剛打開輪盤隨機時：框沒有包住輪盤中心，就換成以輪盤為中心、輪盤四倍大的框（和 Profile.java 的 fitRange 相同）
  function fitRange(p) {
    if (p.joyX >= p.joyRangeX && p.joyX <= p.joyRangeX + p.joyRangeW && p.joyY >= p.joyRangeY && p.joyY <= p.joyRangeY + p.joyRangeH) return;
    p.joyRangeW = Math.min(1, p.joyR * p.screenH / p.screenW * 4); p.joyRangeH = Math.min(1, p.joyR * 4);
    p.joyRangeX = Math.max(0, Math.min(1 - p.joyRangeW, p.joyX - p.joyRangeW / 2));
    p.joyRangeY = Math.max(0, Math.min(1 - p.joyRangeH, p.joyY - p.joyRangeH / 2));
  }

  function uses(p, code) {
    const u = [];
    if (!code) return u;
    const dir = ['移動・上', '移動・左', '移動・下', '移動・右'], type = ['', '按住', '切換', '滑動', '多功能', '背包'];
    if (p.joyOn) p.joyCodes.forEach((c, i) => { if (c === code) u.push(dir[i]); });
    if (p.joyOn && p.sprintOn && (code === 0xE1 || code === 0xE5)) u.push('Shift 奔跑');
    if (p.toggleCode === code) u.push(p.cursorHold ? '按住顯示游標' : '顯示／隱藏游標');
    if (p.cursorDoubleOn && p.cursorDoubleCode === code) u.push('游標顯示時雙擊');
    for (const n of p.nodes) if (n.code === code) u.push('按鍵（' + type[n.type] + '）');
    return u;
  }

  /** 奔跑方式「按一下切換」下面的說明：哪些鍵會取消奔跑（和 Profile.java 的 stopRunNote 相同） */
  function stopRunNote(p) {
    const keys = [...new Set(p.nodes.filter(n => n.stopRun && n.code).map(n => keyName(n.code)))];
    return keys.length ? '會取消奔跑的按鍵：' + keys.join('、') + '。按了之後再按一下 Shift 就重新奔跑。'
      : '遊戲會因為蹲下、趴下、開鏡停止奔跑時：點那個按鍵，打開「按下時取消奔跑」，之後再按一下 Shift 就會重新奔跑，不用按兩下。';
  }

  // Java 的 Math.round：.5 往正無窮

  // 寫入板子的觸發旗標，只有按住類型和背包才有
  // stopRun（按下時取消切換的奔跑）任何類型都能用
  const menuOriginFlag = k => k.type !== MENU || k.menuOrigin === 'button' ? 0 : k.menuOrigin === 'custom' ? 64 : 32;
  const flags = k => trigger(k) | (k.stopRun ? 16 : 0) | menuOriginFlag(k) | (k.type === MENU && k.menuCursor ? 128 : 0);
  function trigger(k) {
    if (k.type === BAG) return k.bagHold ? 1 : 0;   // NF_BAG_HOLD
    if (k.type !== HOLD) return 0;
    const f = k.mode === MODE_TAP_PRESS ? 1 : k.mode === MODE_REPEAT ? 4 : k.mode === MODE_TAP_RELEASE ? 2 : 0;
    return k.holdMs > 0 && k.mode !== MODE_TAP_RELEASE ? f | 8 : f;
  }
  // 輪盤隨機框會寫入板子：輪盤開著、有綁按鍵、框不是空的
  const rangeUsed = p => p.joyOn && p.joyRangeOn && p.joyCodes.some(c => c) &&
    round(F(F(p.joyRangeW) * 65535)) > 0 && round(F(F(p.joyRangeH) * 65535)) > 0;
  // 沒用到版本 3 的功能就照舊寫版本 2，舊韌體也讀得懂
  const needsV3 = p => rangeUsed(p) || p.nodes.slice(0, MAX_NODES).some(k => flags(k) || k.radius !== RADIUS);

  function toBytes(p) {
    const o = [];
    const u8 = v => o.push(v & 0xFF);
    const u16 = v => { v = Math.max(0, Math.min(65535, v)); o.push(v & 0xFF, v >> 8); };
    const frac = v => u16(round(F(F(v) * 65535)));
    const n = Math.min(p.nodes.length, MAX_NODES), v3 = needsV3(p);
    u8(0x4B); u8(0x4D); u8(v3 ? 3 : 2);
    u8(p.rotation); u8(p.toggleCode); u8(n);
    u16(p.screenW); u16(p.screenH);
    for (const c of p.joyCodes) u8(p.joyOn ? c : 0);
    frac(p.joyX); frac(p.joyY); frac(p.joyR);
    frac(p.lookX); frac(p.lookY); frac(p.lookOn ? p.lookW : 0); frac(p.lookOn ? p.lookH : 0);
    u16(round(F(F(p.sensX) * 256))); u16(round(F(F(p.sensY) * 256)));
    u16(p.lookMode); u16(p.sprintOn ? round(F(F(p.sprintReach) * 100)) : 0);
    frac(p.cursorX); frac(p.cursorY);
    u8(Math.max(0, Math.min(80, p.sprintAngle))); u8(Math.max(0, Math.min(20, p.touchMs || 0)));
    u8((p.cursorHold ? 1 : 0) | (p.sprintToggle ? 2 : 0) | cursorSensCode(p.cursorSens) << 2); u8(0);   // [42] bit0 游標按住才顯示、bit1 切換奔跑、bit2..7 游標靈敏度（舊韌體忽略）
    if (v3) {
      const r = rangeUsed(p);
      frac(r ? p.joyRangeX : 0); frac(r ? p.joyRangeY : 0); frac(r ? p.joyRangeW : 0); frac(r ? p.joyRangeH : 0);
    }
    for (let i = 0; i < n; i++) {
      const k = p.nodes[i];
      u8(k.type); u8(k.code); frac(k.x); frac(k.y);
      if (k.type === MENU) { frac(k.menuR); u16(round(F(F(k.menuSens) * 256))); }
      else { frac(k.x2); frac(k.y2); }
      if (v3) {
        const f = flags(k);
        u8(f); u8(k.radius === RADIUS ? 0 : Math.max(1, Math.min(255, k.radius)));
        if (f & 64) { frac(k.menuX); frac(k.menuY); }
        else { u16(f & 8 ? k.holdMs : 0); u16(f & 4 ? k.repeatMs : 0); }
        u8(0); u8(0);                                  // 預留給步驟序列
      }
    }
    return new Uint8Array(o);
  }

  // 板子上的鍵位 -> 模型。按鍵大小、關閉的輪盤和視角原本的位置不在二進位裡，用預設值。不合法時回傳 null。
  function fromBytes(b) {
    if (!b || b.length < 36 || b[0] !== 0x4B || b[1] !== 0x4D || b[2] < 1 || b[2] > 3) return null;
    const v2 = b[2] >= 2, v3 = b[2] === 3, head = v3 ? 52 : v2 ? 44 : 36, size = v3 ? 18 : 10, count = b[5];
    const u16 = i => b[i] | b[i + 1] << 8, f = i => u16(i) / 65535;
    if (b.length < head || b[3] > 3 || count > MAX_NODES || b.length !== head + count * size || !u16(6) || !u16(8)) return null;
    if (v3 && b[43]) return null;
    const p = blank();
    p.rotation = b[3]; p.toggleCode = b[4];
    p.screenW = u16(6); p.screenH = u16(8);
    const codes = [b[10], b[11], b[12], b[13]];
    p.joyOn = codes.some(c => c);
    if (p.joyOn) p.joyCodes = codes;
    p.joyX = f(14); p.joyY = f(16); p.joyR = f(18);
    p.lookOn = u16(24) > 0;
    p.lookX = f(20); p.lookY = f(22);
    if (p.lookOn) { p.lookW = f(24); p.lookH = f(26); }
    p.sensX = u16(28) / 256; p.sensY = u16(30) / 256;
    p.lookMode = b[32] <= 2 ? b[32] : 0;
    const reach = u16(34);
    p.sprintOn = !b[33] && reach >= 110 && reach <= 800;
    if (p.sprintOn) p.sprintReach = reach / 100;
    if (v2) { p.cursorX = f(36); p.cursorY = f(38); p.sprintAngle = Math.min(80, b[40]); p.touchMs = b[41] <= 20 ? b[41] : 0; p.cursorHold = !!(b[42] & 1); p.sprintToggle = !!(b[42] & 2); p.cursorSens = cursorSensOf(b[42] >> 2); }
    if (v3 && u16(48) && u16(50)) {
      p.joyRangeOn = true; p.joyRangeX = f(44); p.joyRangeY = f(46); p.joyRangeW = f(48); p.joyRangeH = f(50);
    }
    for (let i = 0; i < count; i++) {
      const o = head + i * size, k = node(b[o], b[o + 1], f(o + 2), f(o + 4));
      if (k.type < HOLD || k.type > (v2 ? BAG : SWIPE)) return null;
      if (k.type === MENU) {
        k.menuR = f(o + 6); k.menuSens = u16(o + 8) / 256;
        const origin = v3 ? b[o + 10] & 96 : 0;
        k.menuCursor = v3 && !!(b[o + 10] & 128);
        k.menuOrigin = origin & 64 ? 'custom' : origin & 32 ? 'center' : 'button';
        if (k.menuOrigin === 'custom') { k.menuX = f(o + 12); k.menuY = f(o + 14); }
      } else { k.x2 = f(o + 6); k.y2 = f(o + 8); }
      if (v3) {
        if (b[o + 17]) return null;
        k.stopRun = !!(b[o + 10] & 16);
        let fl = b[o + 10] & 15;
        if (k.type === BAG) { k.bagHold = !!(fl & 1); fl = 0; }
        k.mode = fl & 2 ? MODE_TAP_RELEASE : fl & 4 ? MODE_REPEAT : fl & 1 ? MODE_TAP_PRESS : MODE_HOLD;
        if (fl & 8) k.holdMs = u16(o + 12);
        if (fl & 4) k.repeatMs = u16(o + 14);
        if (b[o + 11]) k.radius = b[o + 11];
      }
      p.nodes.push(k);
    }
    return p;
  }

  // 換成板子上的鍵位，保留只存在這裡的東西，和 Profile.java 的 adopt 相同：
  // 按鍵大小（類型和按鍵相同、位置最近的那個）、關閉的視角範圍和輪盤按鍵、關閉時的奔跑距離和輪盤隨機框。不合法時回傳 null。
  function adopt(old, b) {
    const q = fromBytes(b);
    if (!q) return null;
    q.cursorDoubleOn = !!old.cursorDoubleOn;
    q.cursorDoubleCode = old.cursorDoubleCode || CODES.KeyF;
    if (!q.lookOn) { q.lookW = old.lookW; q.lookH = old.lookH; }
    if (!q.joyOn) q.joyCodes = old.joyCodes.slice();
    if (!q.sprintOn) q.sprintReach = old.sprintReach;
    q.sprintSize = old.sprintSize || 0;
    if (!q.joyRangeOn) for (const k of ['joyRangeX', 'joyRangeY', 'joyRangeW', 'joyRangeH']) q[k] = old[k];
    const used = new Set();
    for (const k of q.nodes) {
      let best = -1, bestD = Infinity;
      old.nodes.forEach((n, i) => {
        const d = (n.x - k.x) ** 2 + (n.y - k.y) ** 2;
        if (!used.has(i) && n.type === k.type && n.code === k.code && d < bestD) { best = i; bestD = d; }
      });
      if (best >= 0) {
        used.add(best);
        const previous = old.nodes[best];
        k.size = previous.size;
        if (k.type === MENU && k.menuOrigin === 'center' && Number.isFinite(previous.menuX) && Number.isFinite(previous.menuY)) {
          k.menuX = previous.menuX; k.menuY = previous.menuY;
        }
      }
    }
    return q;
  }

  const api = { adopt, HOLD, TOGGLE, SWIPE, MENU, BAG, MAX_NODES, MODE_HOLD, MODE_TAP_PRESS, MODE_REPEAT, MODE_TAP_RELEASE, RADIUS, REPEAT_MIN, TAP_HOLD_DEFAULT, SIZE, KEYS, GROUPS, CODES, keyName, node, blank, defaults, defaultLook, sprintY, sprintR, setJoyR, snapCursorSens, fitRange, uses, stopRunNote, toBytes, fromBytes };
  if (typeof module !== 'undefined') module.exports = api; else root.Profile = api;
})(this);
