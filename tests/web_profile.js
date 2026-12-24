// 網頁版鍵位編碼（touch-side/web/profile.js）要和 APP 的 Profile.java 逐位元組相同，並能讀回板子的格式。
// 用法：node tests/web_profile.js <Dump.java 寫出的 p1> <p2>
'use strict';
const fs = require('fs'), assert = require('assert');
const P = require('../touch-side/web/profile.js');
const [p1, p2, p3, p4, p5] = process.argv.slice(2).map(f => new Uint8Array(fs.readFileSync(f)));

// 和 Dump.java 的 p 相同的內容
const p = P.defaults();
assert.strictEqual(p.lookMode, 0);
assert.strictEqual(P.defaultLook(false), 0);
assert.strictEqual(P.defaultLook(true), 1);
assert.strictEqual(P.fromBytes(P.toBytes(p)).lookMode, 0);
p.rotation = 3; p.screenW = 2712; p.screenH = 1220; p.sensX = 1.5; p.sensY = .05; p.lookMode = 1; p.sprintOn = true; p.sprintReach = 3.45;
const n = P.node(P.SWIPE, 0xE1, 1, 0); n.x2 = .25; n.y2 = 1; p.nodes.push(n);
p.cursorX = .25; p.cursorY = .75; p.sprintAngle = 30; p.touchMs = 4;
const m = P.node(P.MENU, 0x15, .6, .4); m.menuOrigin = 'button'; m.menuR = .2; m.menuSens = 1.5; m.size = .08; p.nodes.push(m);
assert.deepStrictEqual(Array.from(P.toBytes(p)), Array.from(p1), '網頁和 APP 寫出的鍵位不同');

// 讀回再寫出要一模一樣（APP 寫的、網頁寫的都一樣）
for (const b of [p1, p2]) assert.deepStrictEqual(Array.from(P.toBytes(P.fromBytes(b))), Array.from(b), '讀回後寫出不同');
const q = P.fromBytes(p1);
assert(q.sprintOn && q.lookMode === 1 && q.nodes[6].type === P.MENU && Math.abs(q.nodes[6].menuSens - 1.5) < 1e-9 && q.sprintAngle === 30 && q.touchMs === 4);
assert(P.fromBytes(p2).nodes.length === P.MAX_NODES && !P.fromBytes(p2).joyOn && !P.fromBytes(p2).lookOn);
assert.strictEqual(q.nodes[6].menuOrigin, 'button');
{
  const profile = P.blank(), menu = P.node(P.MENU, 0x15, .6, .4);
  profile.nodes.push(menu);
  assert.strictEqual(P.fromBytes(P.toBytes(profile)).nodes[0].menuOrigin, 'center');
  Object.assign(menu, { menuOrigin: 'custom', menuX: 0, menuY: .75, menuR: .125 });
  const bytes = P.toBytes(profile);
  const read = P.fromBytes(bytes).nodes[0];
  assert.strictEqual(read.menuOrigin, 'custom');
  assert.strictEqual(read.menuX, 0);
  assert(Math.abs(read.menuY - .75) < 1 / 65535 && Math.abs(read.menuR - .125) < 1 / 65535);
  assert.deepStrictEqual(P.toBytes(P.fromBytes(bytes)), bytes);
  menu.menuOrigin = 'center';
  const adopted = P.adopt(profile, P.toBytes(profile)).nodes[0];
  assert.strictEqual(adopted.menuOrigin, 'center');
  assert.strictEqual(adopted.menuX, 0);
  assert.strictEqual(adopted.menuY, .75);
}

// 版本 1（APP 1.9.4 以前）也讀得懂：游標在中心、斜跑 45°
const v1 = Uint8Array.from([...p1.slice(0, 36), ...p1.slice(44, 44 + 6 * 10)]);
v1[2] = 1; v1[5] = 6;
// adopt：內容換成板子的，按鍵大小和關閉的視角範圍留著
{
  const old = P.fromBytes(p1); old.lookW = .4; old.nodes[6].size = .09;
  const web = P.fromBytes(p1); web.lookOn = false; web.nodes.splice(1, 1); web.nodes[0].x = .3;
  const got = P.adopt(old, P.toBytes(web));
  assert.deepStrictEqual(Array.from(P.toBytes(got)), Array.from(P.toBytes(web)), 'adopt 後內容要和板子相同');
  assert(got.lookW === .4 && !got.lookOn && got.nodes[5].size === .09 && got.nodes[0].size === P.SIZE, 'adopt 要保留大小和視角範圍');
  assert.strictEqual(P.adopt(old, bad0()), null);
}
function bad0() { const b = p1.slice(); b[3] = 9; return b; }
const r = P.fromBytes(v1);
assert(r && r.nodes.length === 6 && r.sprintAngle === 45 && r.cursorX === .5);
v1[36 + 5 * 10] = P.MENU; assert.strictEqual(P.fromBytes(v1), null, '版本 1 不該有多功能鍵');

// 不合法的格式
assert.strictEqual(P.fromBytes(p1.slice(0, -1)), null);
const bad = p1.slice(); bad[3] = 4; assert.strictEqual(P.fromBytes(bad), null);
const zero = p1.slice(); zero[6] = zero[7] = 0; assert.strictEqual(P.fromBytes(zero), null);
assert.strictEqual(P.fromBytes(new Uint8Array(0)), null);

// 選鍵分組剛好涵蓋全部按鍵，電腦鍵盤的代碼都有名稱
const all = P.GROUPS.flatMap(g => g[1]);
assert(all.length === P.KEYS.size && new Set(all).size === all.length && all.every(c => P.KEYS.has(c)));
assert(Object.values(P.CODES).every(c => P.KEYS.has(c)));
// 版本 3：和 Dump.java 的 v3sample 相同，要逐位元組一樣；沒用到新功能時維持版本 2
assert.strictEqual(P.toBytes(p)[2], 2);
const v = JSON.parse(JSON.stringify(p));
v.joyRangeOn = true; v.joyRangeX = .05; v.joyRangeY = .4; v.joyRangeW = .3; v.joyRangeH = .55;
v.nodes[0].mode = P.MODE_REPEAT; v.nodes[0].repeatMs = 120;
v.nodes[1].mode = P.MODE_TAP_RELEASE; v.nodes[1].holdMs = 300;
v.nodes[2].holdMs = 250;
v.nodes[3].mode = P.MODE_TAP_PRESS; v.nodes[3].holdMs = 100;
v.nodes[4].radius = 12; v.nodes[6].radius = 20;
assert.deepStrictEqual(Array.from(P.toBytes(v)), Array.from(p3), '版本 3：網頁和 APP 寫出的鍵位不同');
for (const b of [p3, p4]) assert.deepStrictEqual(Array.from(P.toBytes(P.fromBytes(b))), Array.from(b), '版本 3 讀回後寫出不同');
const r3 = P.fromBytes(p3);
assert(r3.joyRangeOn && r3.nodes[0].mode === P.MODE_REPEAT && r3.nodes[0].repeatMs === 120 && r3.nodes[1].mode === P.MODE_TAP_RELEASE &&
       r3.nodes[2].holdMs === 250 && r3.nodes[3].mode === P.MODE_TAP_PRESS && r3.nodes[4].radius === 12 && r3.nodes[5].radius === P.RADIUS);
{ const b = p3.slice(); b[43] = 1; assert.strictEqual(P.fromBytes(b), null); }
{ const old = P.fromBytes(p3); old.joyRangeX = .2; const web = P.fromBytes(p1); const got = P.adopt(old, P.toBytes(web));
  assert(!got.joyRangeOn && got.joyRangeX === .2, 'adopt 要保留關閉的隨機框'); }
// 背包鍵與游標按住才顯示：和 Dump.java 的 g 相同
{
  const g = JSON.parse(JSON.stringify(v));
  assert.strictEqual(P.toBytes(g)[42], 0);
  g.cursorHold = true; g.sprintToggle = true; g.cursorSens = 2;
  const bag = P.node(P.BAG, 0x2B, .3, .25); bag.x2 = .75; bag.y2 = .1; bag.bagHold = true; bag.stopRun = true; g.nodes.push(bag);
  assert.deepStrictEqual(Array.from(P.toBytes(g)), Array.from(p5), '背包鍵：網頁和 APP 寫出的鍵位不同');
  const r = P.fromBytes(p5);
  for (let v = 0; v < 64; v++) assert.strictEqual(P.snapCursorSens(v ? Math.pow(2, (v - 32) / 16) : 1), v ? Math.fround(Math.pow(2, (v - 32) / 16)) : 1);
  assert(r.cursorHold && r.sprintToggle && r.cursorSens === 2 && r.nodes[7].type === P.BAG && r.nodes[7].bagHold && r.nodes[7].stopRun && !r.nodes[0].stopRun && r.nodes[7].mode === P.MODE_HOLD);
  assert.deepStrictEqual(Array.from(P.toBytes(r)), Array.from(p5));
  assert(P.uses(r, 0x2B).includes('按鍵（背包）') && P.uses(r, 0x35).includes('按住顯示游標'));
  const b = p5.slice(); b[52 + 7 * 18] = 6; assert.strictEqual(P.fromBytes(b), null);
}
// 輪盤和奔跑鈕分開調大小：改輪盤大小時奔跑鈕的位置和大小不變；adopt 保留奔跑鈕大小
{ const q = P.blank(); q.joyOn = q.sprintOn = true; q.joyY = .7; q.joyR = .14; q.sprintReach = 2.8;
  const sy = P.sprintY(q), sr = P.sprintR(q);
  P.setJoyR(q, .2);
  assert(Math.abs(P.sprintY(q) - sy) < 1e-6 && Math.abs(P.sprintR(q) - sr) < 1e-9 && q.joyR === .2, '改輪盤大小不動奔跑鈕');
  q.sprintSize = .05; const got = P.adopt(q, P.toBytes(q)); assert(got.sprintSize === .05, 'adopt 保留奔跑鈕大小');
}
console.log('網頁鍵位格式與 APP 一致');

// 直接試首次讀板子的流程，空板依系統決定，已存的 0/1/2 不受預設值影響。
async function checkInitialLook() {
  const html = fs.readFileSync('touch-side/web/CHY.html', 'utf8');
  const body = html.slice(html.indexOf('async function load(quiet'), html.indexOf('async function save()'));
  assert(html.includes('load(true, true);'));
  const read = new Function('P', 'fetch', 'initial', `
    "use strict";
    let p = P.defaults(), rev, board, appChanged, sel;
    const hist = [], hex = String, commit = () => {}, panel = commit, rotation = commit, layout = commit;
    function toast(message) { throw new Error(message); }
    ${body}
    return load(true, initial).then(() => p.lookMode);
  `);
  for (const mode of [0, 1]) {
    const headers = new Map([['X-Look-Mode', String(mode)]]);
    const get = b => async () => ({ headers, arrayBuffer: async () => b });
    assert.strictEqual(await read(P, get([]), true), mode);
    assert.strictEqual(await read(P, get([]), false), 0);
    for (const lookMode of [0, 1, 2]) {
      const b = P.toBytes({ ...P.defaults(), lookMode });
      assert.strictEqual(await read(P, get(b), true), lookMode);
    }
  }
}
checkInitialLook().catch(err => { console.error(err); process.exitCode = 1; });
