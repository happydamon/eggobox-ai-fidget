#include "eggo/web_server.h"

#include "application.h"
#include "eggo/eggo_manager.h"
#include "eggo/settings_store.h"

#include <cJSON.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <mdns.h>
#include <algorithm>
#include <string>
#include <vector>

namespace eggo {

namespace {
constexpr const char* TAG = "EggoStudio";

// Self-contained dark responsive Eggo Studio SPA (embedded in Flash, zero external CDN)
constexpr const char kStudioHtml[] = R"EGGO_HTML(<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1">
<title>Eggo Studio · 微趣匣工坊</title>
<style>
:root{--bg:#06080c;--card:#111520;--border:#22293b;--fg:#eef2f9;--mut:#8b95ad;--pri:#ffb088;--rad:16px}
*{box-sizing:border-box;margin:0;padding:0;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif}
body{background:var(--bg);color:var(--fg);padding:16px;max-width:880px;margin:0 auto;line-height:1.5}
header{display:flex;align-items:center;justify-content:space-between;padding:12px 4px 18px;gap:12px;flex-wrap:wrap}
h1{font-size:21px;font-weight:700;letter-spacing:.4px;display:flex;align-items:center;gap:10px}
.dot{width:11px;height:11px;border-radius:50%;background:var(--pri);box-shadow:0 0 14px var(--pri)}
.tabs{display:flex;gap:8px;margin-bottom:16px;flex-wrap:wrap}
.tab{padding:9px 15px;border-radius:999px;border:1px solid var(--border);background:var(--card);color:var(--mut);cursor:pointer;font-size:13px;transition:.2s}
.tab.active{background:var(--pri);color:#06080c;border-color:var(--pri);font-weight:600}
.panel{display:none}.panel.active{display:block}
.card{background:var(--card);border:1px solid var(--border);border-radius:var(--rad);padding:18px;margin-bottom:14px}
.card h2{font-size:15px;color:var(--pri);margin-bottom:12px;font-weight:600;display:flex;align-items:center;justify-content:space-between;gap:8px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(210px,1fr));gap:14px}
label{display:block;font-size:13px;color:var(--mut);margin-bottom:6px}
input,select,textarea{width:100%;padding:10px 12px;border-radius:10px;border:1px solid var(--border);background:#0b0e16;color:var(--fg);font-size:14px;outline:none}
input:focus,select:focus,textarea:focus{border-color:var(--pri)}
input[type=range]{padding:4px 0;accent-color:var(--pri)}
.swatches{display:flex;gap:8px;flex-wrap:wrap;margin-top:6px}
.swatch{display:flex;align-items:center;gap:6px;padding:7px 12px;border-radius:999px;border:1px solid var(--border);background:#0b0e16;cursor:pointer;font-size:13px}
.swatch.active{border-color:var(--pri);box-shadow:0 0 0 1px var(--pri)}
.swatch i{width:13px;height:13px;border-radius:50%;display:inline-block}
.toggles{display:flex;gap:10px;flex-wrap:wrap;margin-bottom:14px}
.tgl{display:flex;align-items:center;gap:8px;padding:10px 14px;border-radius:12px;border:1px solid var(--border);background:#0b0e16;cursor:pointer;font-size:13px;user-select:none}
.tgl input{width:18px;height:18px;accent-color:var(--pri);cursor:pointer}
.btn{padding:10px 16px;border-radius:12px;border:none;background:var(--pri);color:#06080c;font-weight:600;cursor:pointer;font-size:13px;transition:.15s}
.btn:active{transform:scale(.97)}
.btn-ghost{background:#191f30;color:var(--fg);border:1px solid var(--border)}
.btn-danger{background:#3a1820;color:#ff8a9b;border:1px solid #6b2634}
.btn-sm{padding:6px 11px;font-size:12px;border-radius:9px}
.row{display:flex;flex-direction:column;border-radius:12px;background:#0b0e16;border:1px solid var(--border);margin-bottom:8px;overflow:hidden;transition:border-color .18s}
.row.open{border-color:rgba(255,176,136,.55)}
.row-head{display:flex;align-items:center;justify-content:space-between;gap:10px;padding:11px 13px;cursor:pointer;flex-wrap:wrap;user-select:none}
.row-head:hover{background:#121726}
.row .meta{display:flex;align-items:center;gap:9px;flex:1;min-width:150px}
.chev{font-size:12px;color:var(--mut);transition:transform .2s;display:inline-block;width:14px;text-align:center}
.row.open .chev{transform:rotate(180deg);color:var(--pri)}
.row-guide{display:none;padding:11px 14px 13px;border-top:1px solid #1b2234;background:#080b12;font-size:13px;line-height:1.65;color:#cbd5e1}
.row.open .row-guide{display:block}
.row-guide .g-desc{color:#eef2f9;margin-bottom:6px}
.row-guide .g-play{color:#94a3b8}
.row-guide .g-lbl{display:inline-block;font-size:11px;padding:1px 7px;border-radius:6px;background:rgba(255,176,136,.14);color:var(--pri);margin-right:6px;font-weight:600}
.sys-guide{font-size:13px;color:#cbd5e1;line-height:1.75;background:#0b0e16;border:1px solid var(--border);border-radius:12px;padding:12px 14px;margin-bottom:12px}
.sys-guide b{color:var(--pri)}
.tag{font-size:11px;padding:2px 8px;border-radius:999px;background:#1c2335;color:var(--mut)}
.tag-core{background:rgba(255,176,136,.16);color:var(--pri)}
.actions{display:flex;gap:6px;flex-wrap:wrap}
.toast{position:fixed;bottom:20px;left:50%;transform:translateX(-50%);background:#161c2b;border:1px solid var(--pri);color:var(--fg);padding:10px 20px;border-radius:999px;font-size:13px;opacity:0;pointer-events:none;transition:.25s;z-index:99}
.toast.show{opacity:1}
</style>
</head>
<body>
<header>
  <h1><span class="dot" id="hdrDot"></span>Eggo Studio · 微趣匣</h1>
  <div style="font-size:13px;color:var(--mut)" id="statusTxt">已连接</div>
</header>
<div class="tabs">
  <button class="tab active" onclick="showTab('cal',this)">重力校准与调试</button>
  <button class="tab" onclick="showTab('toys',this)">应用管理</button>
  <button class="tab" onclick="showTab('cfg',this)">伴侣与主题</button>
  <button class="tab" onclick="showTab('wheel',this)">决策转盘</button>
  <button class="tab" onclick="showTab('ctrl',this)">快捷遥控</button>
</div>

<section id="tab-cal" class="panel active">
  <div class="card">
    <h2>
      <span>屏幕亮度与重力轴向实时校准（零重刷 · 立即保存 NVS）</span>
      <div style="display:flex;gap:6px;flex-wrap:wrap">
        <button class="btn btn-sm btn-ghost" onclick="openToy('control_center')">控制中心</button>
        <button class="btn btn-sm" onclick="openToy('imu_cal')">校准球</button>
      </div>
    </h2>
    <div style="margin-bottom:14px">
      <label>AMOLED 屏幕亮度（实时调节）：<strong id="brightVal" style="color:var(--pri)">85%</strong></label>
      <input type="range" id="brightness" min="10" max="100" step="1" value="85"
             oninput="document.getElementById('brightVal').textContent=this.value+'%'"
             onchange="syncImuLive()">
    </div>
    <p style="font-size:13px;color:var(--mut);margin-bottom:14px">在设备上打开「重力校准」页，倾斜机身观察发光水银球方向；若滚动方向与倾斜不一致，点击下方开关 5 秒即可精准对齐。</p>
    <div class="toggles">
      <label class="tgl"><input type="checkbox" id="imu_swap_xy" onchange="syncImuLive()"> 交换 XY 轴</label>
      <label class="tgl"><input type="checkbox" id="imu_invert_x" onchange="syncImuLive()"> 反转 X 轴</label>
      <label class="tgl"><input type="checkbox" id="imu_invert_y" onchange="syncImuLive()"> 反转 Y 轴</label>
      <label class="tgl"><input type="checkbox" id="imu_invert_z" onchange="syncImuLive()"> 反转 Z 轴（扣放）</label>
    </div>
    <div style="margin-bottom:14px">
      <label>倾斜重力灵敏度：<strong id="sensVal" style="color:var(--pri)">1.00x</strong></label>
      <input type="range" id="imu_sensitivity" min="0.50" max="2.00" step="0.05" value="1.00"
             oninput="document.getElementById('sensVal').textContent=parseFloat(this.value).toFixed(2)+'x'"
             onchange="syncImuLive()">
    </div>
    <div class="toggles" style="margin-bottom:0">
      <label class="tgl"><input type="checkbox" id="auto_rotate" onchange="syncImuLive()"> 屏幕跟随重力自动旋转（情绪脸 / 抽屉 / 固定方向应用）</label>
      <label class="tgl"><input type="checkbox" id="show_fps" onchange="syncImuLive()"> 屏幕左上角显示实时 FPS 监控</label>
    </div>
  </div>
  <div class="card">
    <h2>物理重力预设</h2>
    <div style="display:flex;gap:10px;flex-wrap:wrap">
      <button class="btn btn-ghost" onclick="doAction({action:'gravity',preset:'earth'})">🌍 地球 (1.0G)</button>
      <button class="btn btn-ghost" onclick="doAction({action:'gravity',preset:'moon'})">🌙 月球 (0.25G)</button>
      <button class="btn btn-ghost" onclick="doAction({action:'gravity',preset:'zero_g'})">🚀 失重太空 (0G)</button>
    </div>
  </div>
</section>

<section id="tab-toys" class="panel">
  <div class="card">
    <h2>全部应用管理与玩法指南</h2>
    <div class="sys-guide">
      <b>全局手势与实体键：</b>待机情绪脸底部上滑 / 短按功能键打开蜂窝抽屉；顶部下滑进入「控制中心」；任意应用内最顶部下滑或短按返回情绪脸；屏幕最左右边缘长滑切换应用；双击 BOOT 键循环调亮度（25%→55%→80%→100%）；长按实体键切换小智联动/静默纯盘；扣放机身朝下自动物理免打扰息屏。
    </div>
    <p style="font-size:13px;color:var(--mut);margin-bottom:12px">点击任意应用可展开查看<b>详细介绍与玩法说明</b>；支持勾选显示、调整排序及点击「立即打开」实时切换。</p>
    <div id="allToysList"></div>
    <div style="margin-top:14px;display:flex;gap:10px;flex-wrap:wrap">
      <button class="btn" onclick="saveToys()">保存应用显示与排序</button>
      <button class="btn btn-ghost" onclick="openToy('mood_face')">返回情绪脸待机</button>
    </div>
  </div>
</section>

<section id="tab-cfg" class="panel">
  <div class="card">
    <h2>伴侣档案与主题色</h2>
    <div class="grid">
      <div><label>宠物昵称</label><input id="pet_name" maxlength="24"></div>
      <div><label>性格设定</label>
        <select id="personality">
          <option value="温柔治愈">温柔治愈</option>
          <option value="毒舌搞笑">毒舌搞笑</option>
          <option value="亲子耐心">亲子耐心</option>
        </select>
      </div>
      <div><label>运行模式</label>
        <select id="run_mode">
          <option value="LINKED">小智联动 (LINKED)</option>
          <option value="SILENT">静默纯盘 (SILENT)</option>
        </select>
      </div>
      <div><label>话痨度</label>
        <select id="talkativeness">
          <option value="OFF">闭麦静音 (OFF)</option>
          <option value="RESULT_ONLY">仅事件点评 (RESULT_ONLY)</option>
          <option value="ACTIVE">主动互动 (ACTIVE)</option>
        </select>
      </div>
    </div>
    <div style="margin-top:14px">
      <label>全局主题配色</label>
      <div class="swatches" id="swatches"></div>
      <div style="display:flex;gap:10px;align-items:center;margin-top:10px">
        <label style="margin:0;white-space:nowrap">自定义 Hex:</label>
        <input id="custom_hex" placeholder="#FFB088（留空使用预设）" style="max-width:200px">
        <input type="color" id="color_pick" style="width:48px;height:38px;padding:2px;cursor:pointer">
      </div>
    </div>
  </div>
  <div class="card">
    <h2>番茄钟与电源参数</h2>
    <div class="grid">
      <div><label>番茄钟三档时长（分钟，逗号分隔）</label><input id="pomodoro_presets" placeholder="5,15,25"></div>
      <div><label>摇晃灵敏度阈值 (0.8 ~ 4.0g)</label><input id="shake_threshold" type="number" step="0.05" min="0.8" max="4.0"></div>
      <div><label>扣放免打扰延时 (ms)</label><input id="face_down_delay_ms" type="number" step="100" min="300" max="10000"></div>
      <div><label>无操作息屏时间 (秒，0=常亮)</label><input id="sleep_timeout_s" type="number" min="0" max="3600"></div>
      <div><label>微玩具音效音量 (0 ~ 100)</label><input id="sfx_volume" type="number" min="0" max="100"></div>
    </div>
    <div style="margin-top:16px"><button class="btn" onclick="saveConfig()">保存配置并立即生效</button></div>
  </div>
</section>

<section id="tab-wheel" class="panel">
  <div class="card">
    <h2>灵感决策转盘分组管理</h2>
    <div id="wheelList"></div>
    <div style="margin-top:14px;display:flex;gap:10px;flex-wrap:wrap">
      <button class="btn btn-ghost" onclick="addWheelGroup()">+ 新增题库分组</button>
      <button class="btn" onclick="saveWheels()">保存全部题库</button>
    </div>
  </div>
</section>

<section id="tab-ctrl" class="panel">
  <div class="card">
    <h2>系统动作</h2>
    <div style="display:flex;gap:10px;flex-wrap:wrap">
      <button class="btn btn-ghost" onclick="openToy('mood_face')">返回主情绪脸</button>
      <button class="btn btn-ghost" onclick="openToy('imu_cal')">打开重力校准页</button>
      <button class="btn btn-ghost" onclick="if(confirm('重置孵化状态并重播摇蛋仪式？'))doAction({action:'rehatch'})">🥚 重新孵蛋</button>
      <button class="btn btn-danger" onclick="if(confirm('确定重启 EggoBox？'))doAction({action:'reboot'})">🔄 重启设备</button>
    </div>
  </div>
</section>

<div class="toast" id="toast"></div>
<script>
const PALETTES=[
  {id:'peach',name:'晨曦蜜桃杏',hex:'#FFB088'},
  {id:'butter',name:'奶油暖阳黄',hex:'#FFE08A'},
  {id:'sage',name:'鼠尾草浅绿',hex:'#9ED8B5'},
  {id:'sky',name:'柔雾晴空蓝',hex:'#8EC8F6'},
  {id:'aurora',name:'暗夜极光青',hex:'#66F0E0'}
];
const CAT_ZH={physics:'物理',fidget:'解压',calm:'静心',utility:'工具',game:'游戏'};
const TOY_GUIDES={
  soft_jelly:{d:'16 节点 Verlet 弹簧质点软体果冻怪，带灵动惯性大眼睛与 Q 弹碰撞压扁回弹。',p:'倾斜机身让果冻四处滚落撞墙；手指按住果冻边缘任意拉扯变形再松手弹飞；猛摇机身让果冻剧烈颤抖并迸发粒子。'},
  marble_maze:{d:'满屏 9×9 原生方形随机迷宫，每次进入或通关都会自动生成全新路线与能量星。',p:'倾斜机身控制金属滚珠穿越迷宫、收集 3 颗旋转金星并滚入角落发光传送门过关；也可手指辅助轻推。'},
  liquid_pomodoro:{d:'32 列浅水波列物理番茄钟，真实呈现随重力晃动的双层折射液面与上升微气泡。',p:'轻点屏幕开始/暂停；长按屏幕重置倒计时；旋转机身或点击下方档位切换 3 档番茄时长（可在后台自定义）。'},
  fluid_aurora:{d:'实时 2D 流体速度场与 RGB 极光染料模拟，带来丝滑炫彩的暗夜极光视觉体验。',p:'手指在屏幕上滑动搅动极光漩涡彩带；倾斜机身让极光沿重力流淌；摇晃机身触发极光爆发与空灵和弦。'},
  wooden_fish:{d:'3D 立体檀木电子木鱼，配专属合成檀木敲击音与 NVS 永久功德累计。',p:'点击屏幕敲击木鱼飘出「功德 +1 / 烦恼 -1 / 好运 +1」；点击顶部胶囊开启/关闭自动禅修连敲；摇晃机身触发颂钵净化（功德 +10）；连点两次右下「清零」（或长按底部）可重置功德数。'},
  pool:{d:'方形六袋祖母绿职业桌球台，内置 8 颗 3D 光影彩色球与真实库边弹性碰撞。',p:'按住母球（白球）向后拖拽拉出瞄准线并松手击球，将彩球打入 4 个角袋或 2 个腰袋；摇晃机身重新摆球开局。'},
  whack_mole:{d:'3×3 街机触控打地鼠，含普通萌鼠、黄金星鼠、炸弹鼠与「头盔硬汉怪」彩蛋。',p:'30 秒内猛戳冒头的地鼠连击得分，躲开红色炸弹鼠；遇到戴钢盔的硬汉怪直接敲会弹开——「摇晃机身」可释放全屏震荡波把钢盔震飞并震晕所有头盔怪，再点直接拿高分！'},
  game_2048:{d:'专为方屏定制的 4×4 经典 2048 数字合并，支持划屏与自适应手持轻歪双操控。',p:'支持任意手持倾角游玩（无需放平）：手指上下左右划屏，或以当前握姿为基准向四向轻歪手腕即可合并方块（边缘会亮起方向提示光带），冲击 2048；点击右上角「重开」随时开新局。'},
  dungeon_9:{d:'3×3 单人肉鸽卡牌地牢，极耐玩的策略生存冒险。',p:'点击主角上下左右相邻卡牌（或四向划屏）移动：拾取「剑」抵挡怪物伤害、喝「药水」回血、捡「金币」冲高分、踩「符文炸弹」震伤四周怪物！'},
  lock_pick:{d:'Pop-the-Lock 极简圆环单键卡点开锁，高颜值与上头爽感拉满。',p:'盯紧旋转指针，在指针重合金色目标点的瞬间轻点屏幕任意位置！命中即刻反转加速并倒计剩余锁芯，全部命中弹开锁环进入更刺激的下一关。'},
  lights_out:{d:'5×5 霓虹晶格纯益智熄灯矩阵，每一关都经数学保底可解。',p:'点击任意格子会同时翻转自身及上下左右 4 格的亮灭状态，目标是让全部 25 盏灯彻底熄灭；点击右上角「重来」可复原当前关卡。'},
  simon_says:{d:'四色发光音律记忆圆环，融合空灵手碟旋律的视听记忆挑战。',p:'先观看并聆听四色弧段亮起播放的旋律顺序，待中心圆环变绿后按相同顺序依次点击对应象限；每过一轮自动增加一个音符并加快节奏。'},
  bop_it:{d:'微趣匣招牌全传感器体感指令秀，把触控、倾斜与摇晃无缝串联。',p:'在外圈倒计时归零前快速响应屏幕指令：「戳一下」点屏幕、「向左歪 / 向右歪」倾斜机身、「摇一摇」晃动机身；连击越高节奏越快，挑战极限反应！'},
  beat_pad:{d:'双模式桌面微型音乐盒：9 键 Teenage Engineering 风格硅胶鼓垫 + 9 音空灵手碟。',p:'顶部切换「电子鼓垫 / 空灵手碟」与 108 BPM「伴奏」循环；手指点击或直接滑动连击滚奏；摇晃机身当作沙锤伴奏。'},
  control_center:{d:'Apple Watch 风格快捷控制中心，一站式调节硬件亮度、音效音量与核心开关。',p:'上下拖动左侧太阳滑块实时调节 AMOLED 亮度（10%~100%），拖动右侧滑块调节音效音量；点击下方 4 枚快捷磁贴切换自动旋转、静默模式、重力预设或立即息屏。'},
  water_ring:{d:'复古怀旧水压套圈机，模拟二维水中浮力、水流喷射与 10 枚立体圆环套柱。',p:'倾斜机身调整圆环重心；点按左下角/右下角「左喷流 / 右喷流」从底部喷出气泡水流将圆环冲起并套入两根立柱，全部套满后摇晃即可重玩。'},
  candle:{d:'多层流体光学电子烛火，融合六轴反重力摇曳与双麦克风真实吹气交互。',p:'倾斜手腕观察火苗反重力自然摇摆；对着麦克风轻吹一口气可真实吹灭烛火并升起青烟；摇晃机身或手指轻划灯芯如划火柴般重新点燃。'},
  stopwatch:{d:'Apple Watch 风格精准计时秒表，带 60 秒流光扫秒环与分圈计次记录。',p:'点击表盘或右下角「开始 / 暂停」控制计时；运行中点击左下角「计次」记录单圈成绩，暂停时点击「复位」清零。'},
  timer:{d:'极速倒计时工具，配备顶部快捷时间标签与橙色圆环进度显示。',p:'点击顶部 1/3/5/10 分钟快速选时，或底部「-1分 / +1分」微调；点击表盘或底部按钮开始/暂停，时间到响起颂钵提示音。'},
  counter:{d:'带弹性缩放与光波扩散反馈的质感电子计数器，每满 10 次触发悦耳提示音。',p:'轻点屏幕中央任意位置即可 +1；点击底部「-1」减一或「清零」归零（最高支持 9999）。'},
  hourglass:{d:'支持四向重力自适应旋转的钛金香槟色真实颗粒沙漏，纯颗粒下落与顶端飞溅效果。',p:'将机身向 0°/90°/180°/270° 任意方向旋转，沙漏自动转正并重置为 100% 重新计时；点击顶部或底部可在 1、3、5、10、15、30 分钟 6 档时长间循环切换；点击玻璃中部立即重置沙量。'},
  imu_cal:{d:'实时六轴重力方向可视化校准球，免重刷固件即可在线对齐物理方向。',p:'倾斜机身观察发光水银球滚动方向与箭头；若方向不一致，直接点击屏幕下方或网页端「交换 XY / 反转 X / 反转 Y」立即生效并写入 NVS。'},
  zen_sand:{d:'320 颗双色发光结晶流沙盒，采用空间堆积滑坡引擎实现丝滑 360° 沙堆流动。',p:'任意倾斜机身观看细沙真实滑坡堆积；手指在沙中滑过可推开沙粒并荡出波纹；摇晃机身掀起星沙漩涡；点击顶部胶囊切换 3 套流沙配色。'},
  dice_box:{d:'1~6 颗 3D 圆角发光物理骰子盒，碰撞弹跳并自动统计总点数。',p:'摇晃机身掷出骰子并伴随脆响，放平停稳后顶部高亮总点数；点击顶部「- / +」自由增减骰子数量。'},
  bubble_wrap:{d:'38 颗蜂窝错落排布的真正无限解压泡泡纸，戳破的泡泡数秒后会自动弹性鼓起复原。',p:'手指单点或连续划过爆破泡泡，伴随清脆「啵啵」声与粒子火花；摇晃机身瞬间整版复原。'},
  mech_key:{d:'超大拟物客制化机械轴试轴器，内置 6 种高还原合成轴体音效与按下/抬起双段音。',p:'点击中央大键帽畅快连敲体验 100Hz 零漏键手感；点击顶部胶囊左右两侧在「青轴 / 麻将轴 / 红轴 / 茶轴 / 圣熊猫 / 静电容」6 种轴体间一键切换。'},
  ratchet_dial:{d:'24 齿精密金属阻尼棘轮旋钮，带真实角动量惯性滑行与清晰机械棘齿刻度音。',p:'单指沿圆环画圈拨动或甩动旋钮，体验每越过一齿的清脆「咔哒」反馈与顶部棘爪微光。'},
  box_breathing:{d:'专为方屏设计的 4-4-4-4 四边方框呼吸冥想引导，帮助快速平复心率与减压。',p:'跟随发光光球沿正方形四边匀速游走：上边吸气 4 秒 → 右边屏息 4 秒 → 下边呼气 4 秒 → 左边屏息 4 秒，换边轻响风铃。'},
  rain_window:{d:'夜间微雾玻璃窗雨滴模拟器，发光雨滴沿真实重力方向缓缓滑落、汇聚并留下渐变水痕。',p:'倾斜机身改变雨滴滑落方向；手指划过玻璃即可擦拭水滴，配轻柔雨声氛围白噪音。'},
  decision_wheel:{d:'多分组灵感决策大转盘，支持网页端自定义题库及小智 AI 语音即时写入选项。',p:'点击顶部标题切换不同题库分组；摇晃机身或滑动/点击转盘高速旋转，指针减速停稳后揭晓中奖结果。'},
  bubble_level:{d:'高精度双轴圆形气泡水平仪，实时数字显示 X / Y 倾角读数。',p:'将机身贴合待测平面观察发光气泡位置；当双轴倾角偏差均小于 0.5° 时全框泛起柔和绿光并响起清脆「叮」提示音。'},
  gravity_catch:{d:'30 秒快节奏重力接接乐小游戏，接住星块按五声音阶递增发声并自动记录最高分。',p:'左右倾斜机身移动底部发光托盘接住落下的彩色星块（漏接 3 次或时间结束结算成绩）；结束后摇晃机身或轻点屏幕立即重开。'}
};
let selPalette='peach', toysData=[], wheelGroups=[], openToyId='';
function toast(m){const t=document.getElementById('toast');t.textContent=m;t.classList.add('show');clearTimeout(t._tm);t._tm=setTimeout(()=>t.classList.remove('show'),2000);}
function showTab(id,el){document.querySelectorAll('.panel').forEach(p=>p.classList.remove('active'));document.querySelectorAll('.tab').forEach(b=>b.classList.remove('active'));document.getElementById('tab-'+id).classList.add('active');el.classList.add('active');}
function applyAccent(hex){if(/^#[0-9a-fA-F]{6}$/.test(hex)){document.documentElement.style.setProperty('--pri',hex);}}
function renderSwatches(){
  const box=document.getElementById('swatches');box.innerHTML='';
  PALETTES.forEach(p=>{
    const d=document.createElement('div');d.className='swatch'+(selPalette===p.id?' active':'');
    d.innerHTML=`<i style="background:${p.hex}"></i><span>${p.name}</span>`;
    d.onclick=()=>{selPalette=p.id;document.getElementById('custom_hex').value='';applyAccent(p.hex);renderSwatches();};
    box.appendChild(d);
  });
}
document.getElementById('color_pick').oninput=e=>{document.getElementById('custom_hex').value=e.target.value.toUpperCase();applyAccent(e.target.value);};

async function loadAll(){
  const cfg=await (await fetch('/api/config')).json();
  document.getElementById('pet_name').value=cfg.pet_name||'蛋宝';
  document.getElementById('personality').value=cfg.personality||'温柔治愈';
  document.getElementById('run_mode').value=cfg.run_mode||'LINKED';
  document.getElementById('talkativeness').value=cfg.talkativeness||'RESULT_ONLY';
  selPalette=cfg.palette_id||'peach';
  document.getElementById('custom_hex').value=cfg.custom_hex||'';
  const pal=PALETTES.find(x=>x.id===selPalette)||PALETTES[0];
  applyAccent(cfg.custom_hex||pal.hex);
  document.getElementById('color_pick').value=cfg.custom_hex||pal.hex;
  renderSwatches();
  document.getElementById('pomodoro_presets').value=(cfg.pomodoro_presets||[5,15,25]).join(',');
  document.getElementById('shake_threshold').value=cfg.shake_threshold||1.55;
  document.getElementById('face_down_delay_ms').value=cfg.face_down_delay_ms||1000;
  document.getElementById('sleep_timeout_s').value=cfg.sleep_timeout_s??120;
  document.getElementById('sfx_volume').value=cfg.sfx_volume??75;
  document.getElementById('imu_swap_xy').checked=!!cfg.imu_swap_xy;
  document.getElementById('imu_invert_x').checked=!!cfg.imu_invert_x;
  document.getElementById('imu_invert_y').checked=!!cfg.imu_invert_y;
  document.getElementById('imu_invert_z').checked=!!cfg.imu_invert_z;
  const sens=cfg.imu_sensitivity||1.0;
  document.getElementById('imu_sensitivity').value=sens;
  document.getElementById('sensVal').textContent=parseFloat(sens).toFixed(2)+'x';
  const br=cfg.brightness??85;
  document.getElementById('brightness').value=br;
  document.getElementById('brightVal').textContent=br+'%';
  document.getElementById('show_fps').checked=!!cfg.show_fps;
  document.getElementById('auto_rotate').checked=(cfg.auto_rotate!==false);
  const fpsTxt=cfg.fps?(' · '+Math.round(cfg.fps)+' FPS'):'';
  document.getElementById('statusTxt').textContent='当前: '+(cfg.active_toy||'mood_face')+fpsTxt;

  const td=await (await fetch('/api/toys')).json();
  toysData=td.toys||[];renderToys();
  const wd=await (await fetch('/api/wheel')).json();
  wheelGroups=wd.groups||[];renderWheels();
}

async function syncImuLive(){
  const body={
    brightness:parseInt(document.getElementById('brightness').value,10)||85,
    imu_swap_xy:document.getElementById('imu_swap_xy').checked,
    imu_invert_x:document.getElementById('imu_invert_x').checked,
    imu_invert_y:document.getElementById('imu_invert_y').checked,
    imu_invert_z:document.getElementById('imu_invert_z').checked,
    imu_sensitivity:parseFloat(document.getElementById('imu_sensitivity').value)||1.0,
    show_fps:document.getElementById('show_fps').checked,
    auto_rotate:document.getElementById('auto_rotate').checked
  };
  await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
  toast('已实时生效并保存 NVS');
}

async function saveConfig(){
  const pomo=document.getElementById('pomodoro_presets').value.split(',').map(x=>parseInt(x.trim(),10)).filter(x=>!isNaN(x)&&x>0);
  const body={
    pet_name:document.getElementById('pet_name').value.trim()||'蛋宝',
    personality:document.getElementById('personality').value,
    run_mode:document.getElementById('run_mode').value,
    talkativeness:document.getElementById('talkativeness').value,
    palette_id:selPalette,
    custom_hex:document.getElementById('custom_hex').value.trim(),
    pomodoro_presets:pomo.length===3?pomo:[5,15,25],
    shake_threshold:parseFloat(document.getElementById('shake_threshold').value)||1.55,
    face_down_delay_ms:parseInt(document.getElementById('face_down_delay_ms').value,10)||1000,
    sleep_timeout_s:parseInt(document.getElementById('sleep_timeout_s').value,10)||0,
    sfx_volume:parseInt(document.getElementById('sfx_volume').value,10)||75
  };
  await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
  toast('配置已保存并生效');
}

function toggleToyGuide(id){openToyId=(openToyId===id)?'':id;renderToys();}
function renderToys(){
  const box=document.getElementById('allToysList');
  box.innerHTML='';
  toysData.forEach((t,i)=>{
    const cat=CAT_ZH[t.category]||t.category||'应用';
    const g=TOY_GUIDES[t.id]||{d:'微趣匣内置趣味互动应用。',p:'点击「立即打开」即可在设备上体验。'};
    const isOpen=(openToyId===t.id);
    const r=document.createElement('div');r.className='row'+(isOpen?' open':'');
    r.innerHTML=`<div class="row-head" onclick="toggleToyGuide('${t.id}')">
      <div class="meta">
        <input type="checkbox" style="width:18px;height:18px" ${t.enabled?'checked':''} onclick="event.stopPropagation()" onchange="toysData[${i}].enabled=this.checked">
        <span class="chev">▾</span>
        <strong>${t.name}</strong>
        <span class="tag">${cat}</span>
        <span style="font-size:12px;color:var(--mut)">${t.id}</span>
      </div>
      <div class="actions" onclick="event.stopPropagation()">
        <button class="btn btn-ghost btn-sm" onclick="moveToy(${i},-1)">↑</button>
        <button class="btn btn-ghost btn-sm" onclick="moveToy(${i},1)">↓</button>
        <button class="btn btn-sm" onclick="openToy('${t.id}')">立即打开</button>
      </div>
    </div>
    <div class="row-guide">
      <div class="g-desc"><span class="g-lbl">介绍</span>${g.d}</div>
      <div class="g-play"><span class="g-lbl">玩法</span>${g.p}</div>
    </div>`;
    box.appendChild(r);
  });
}
function moveToy(i,d){const j=i+d;if(j<0||j>=toysData.length)return;[toysData[i],toysData[j]]=[toysData[j],toysData[i]];renderToys();}
async function saveToys(){
  const enabled_toys=toysData.filter(t=>t.enabled).map(t=>t.id);
  await fetch('/api/toys',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({enabled_toys})});
  toast('抽屉玩具列表已保存');
}
async function openToy(id){
  await fetch('/api/action',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({action:'open_toy',toy_id:id})});
  toast('已在设备上打开: '+id);
}

function renderWheels(){
  const box=document.getElementById('wheelList');box.innerHTML='';
  wheelGroups.forEach((g,i)=>{
    const d=document.createElement('div');d.className='card';d.style.background='#0b0e16';
    d.innerHTML=`<div style="display:flex;gap:8px;margin-bottom:8px"><input value="${g.title}" oninput="wheelGroups[${i}].title=this.value" placeholder="分组标题"><button class="btn btn-danger btn-sm" onclick="wheelGroups.splice(${i},1);renderWheels()">删除</button></div>
    <label>选项（每行一个或用逗号分隔）</label>
    <textarea rows="3" oninput="wheelGroups[${i}].options=this.value.split(/[,，\\n]/).map(s=>s.trim()).filter(Boolean)">${(g.options||[]).join('，')}</textarea>`;
    box.appendChild(d);
  });
}
function addWheelGroup(){wheelGroups.push({title:'新题库',options:['选项A','选项B','选项C']});renderWheels();}
async function saveWheels(){
  await fetch('/api/wheel',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({groups:wheelGroups})});
  toast('决策转盘题库已保存');
}
async function doAction(payload){
  await fetch('/api/action',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(payload)});
  toast('指令已发送');
}
loadAll();
</script>
</body>
</html>
)EGGO_HTML";

std::string ReadRequestBody(httpd_req_t* req) {
    size_t len = req->content_len;
    if (len == 0 || len > 8192) return {};
    std::string body(len, '\0');
    size_t got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, body.data() + got, len - got);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            return {};
        }
        got += static_cast<size_t>(r);
    }
    return body;
}

esp_err_t SendJson(httpd_req_t* req, const std::string& json, const char* status = "200 OK") {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json.c_str(), json.size());
}

}  // namespace

EggoWebServer::~EggoWebServer() { Stop(); }

void EggoWebServer::Start() {
    if (server_ != nullptr) return;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_handlers = 10;
    config.stack_size = 6144;
    config.core_id = 0;
    config.lru_purge_enable = true;

    esp_err_t err = httpd_start(&server_, &config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to start Eggo Studio HTTP server: %s", esp_err_to_name(err));
        server_ = nullptr;
        return;
    }

    auto reg = [this](const char* uri, httpd_method_t method,
                      esp_err_t (*handler)(httpd_req_t*)) {
        httpd_uri_t u = {
            .uri = uri,
            .method = method,
            .handler = handler,
            .user_ctx = this,
        };
        httpd_register_uri_handler(server_, &u);
    };

    reg("/", HTTP_GET, HandleIndex);
    reg("/api/config", HTTP_GET, HandleGetConfig);
    reg("/api/config", HTTP_POST, HandlePostConfig);
    reg("/api/toys", HTTP_GET, HandleGetToys);
    reg("/api/toys", HTTP_POST, HandlePostToys);
    reg("/api/wheel", HTTP_GET, HandleGetWheel);
    reg("/api/wheel", HTTP_POST, HandlePostWheel);
    reg("/api/action", HTTP_POST, HandlePostAction);
    reg("/api/screenshot", HTTP_GET, HandleGetScreenshot);

    if (!mdns_started_) {
        if (mdns_init() == ESP_OK) {
            mdns_hostname_set("eggobox");
            mdns_instance_name_set("EggoBox Studio");
            mdns_service_add("EggoBox Studio", "_http", "_tcp", 80, nullptr, 0);
            mdns_started_ = true;
            ESP_LOGI(TAG, "mDNS registered: http://eggobox.local");
        }
    }

    ESP_LOGI(TAG, "Eggo Studio HTTP server started on port 80 (Core 0)");
}

void EggoWebServer::Stop() {
    if (server_ != nullptr) {
        httpd_stop(server_);
        server_ = nullptr;
        ESP_LOGI(TAG, "Eggo Studio HTTP server stopped");
    }
    if (mdns_started_) {
        mdns_free();
        mdns_started_ = false;
    }
}

esp_err_t EggoWebServer::HandleIndex(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kStudioHtml, sizeof(kStudioHtml) - 1);
}

esp_err_t EggoWebServer::HandleGetConfig(httpd_req_t* req) {
    std::string base = SettingsStore::GetInstance().ConfigToJson();
    cJSON* root = cJSON_Parse(base.c_str());
    if (root == nullptr) root = cJSON_CreateObject();
    auto& mgr = EggoManager::GetInstance();
    auto imu = mgr.GetImuSnapshot();
    cJSON_AddStringToObject(root, "active_toy", mgr.GetActiveToyId().c_str());
    cJSON_AddStringToObject(root, "gravity_preset", mgr.GetGravityPreset().c_str());
    cJSON_AddStringToObject(root, "ip", mgr.GetLanIp().c_str());
    cJSON_AddNumberToObject(root, "fps", mgr.GetCurrentFps());
    cJSON_AddNumberToObject(root, "render_ms", mgr.GetRenderMs());
    cJSON_AddNumberToObject(root, "blit_ms", mgr.GetBlitMs());
    cJSON_AddNumberToObject(root, "imu_ax", imu.ax);
    cJSON_AddNumberToObject(root, "imu_ay", imu.ay);
    cJSON_AddNumberToObject(root, "imu_az", imu.az);
    cJSON_AddNumberToObject(root, "imu_gx", imu.gravity_x);
    cJSON_AddNumberToObject(root, "imu_gy", imu.gravity_y);
    cJSON_AddBoolToObject(root, "imu_ok", imu.sensor_ok);
    char* printed = cJSON_PrintUnformatted(root);
    std::string out = printed ? printed : "{}";
    if (printed) cJSON_free(printed);
    cJSON_Delete(root);
    return SendJson(req, out);
}

esp_err_t EggoWebServer::HandlePostConfig(httpd_req_t* req) {
    std::string body = ReadRequestBody(req);
    cJSON* root = cJSON_Parse(body.c_str());
    if (!root) return SendJson(req, R"({"ok":false,"error":"invalid json"})", "400 Bad Request");

    bool ok = SettingsStore::GetInstance().UpdateConfigFromJson(root);
    cJSON_Delete(root);
    if (ok) {
        auto cfg = SettingsStore::GetInstance().GetConfig();
        EggoManager::GetInstance().SetBrightness(cfg.brightness, false);
        Application::GetInstance().SetEggoDndMuted(cfg.run_mode == RunMode::SILENT ||
                                                   EggoManager::GetInstance().IsDndSleeping());
        EggoManager::GetInstance().ShowToast("配置已实时同步", 1.3f);
    }
    return SendJson(req, ok ? R"({"ok":true})" : R"({"ok":false})");
}

esp_err_t EggoWebServer::HandleGetToys(httpd_req_t* req) {
    auto all_metas = EggoManager::GetInstance().GetAllToyMetas();
    auto enabled = SettingsStore::GetInstance().GetConfig().enabled_toys;

    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_CreateArray();

    std::vector<std::string> emitted;
    for (const auto& eid : enabled) {
        for (const auto& m : all_metas) {
            if (m.id == eid) {
                cJSON* o = cJSON_CreateObject();
                cJSON_AddStringToObject(o, "id", m.id.c_str());
                cJSON_AddStringToObject(o, "name", m.name.c_str());
                cJSON_AddStringToObject(o, "category", m.category.c_str());
                cJSON_AddBoolToObject(o, "enabled", true);
                cJSON_AddItemToArray(arr, o);
                emitted.push_back(m.id);
                break;
            }
        }
    }
    for (const auto& m : all_metas) {
        if (std::find(emitted.begin(), emitted.end(), m.id) == emitted.end()) {
            cJSON* o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "id", m.id.c_str());
            cJSON_AddStringToObject(o, "name", m.name.c_str());
            cJSON_AddStringToObject(o, "category", m.category.c_str());
            cJSON_AddBoolToObject(o, "enabled", false);
            cJSON_AddItemToArray(arr, o);
        }
    }
    cJSON_AddItemToObject(root, "toys", arr);
    char* str = cJSON_PrintUnformatted(root);
    std::string out = str ? str : R"({"toys":[]})";
    if (str) cJSON_free(str);
    cJSON_Delete(root);
    return SendJson(req, out);
}

esp_err_t EggoWebServer::HandlePostToys(httpd_req_t* req) {
    std::string body = ReadRequestBody(req);
    cJSON* root = cJSON_Parse(body.c_str());
    if (!root) return SendJson(req, R"({"ok":false})", "400 Bad Request");

    if (auto* open_v = cJSON_GetObjectItem(root, "open_toy");
        cJSON_IsString(open_v) && open_v->valuestring[0]) {
        EggoManager::GetInstance().SwitchToToy(open_v->valuestring);
    }

    if (auto* arr = cJSON_GetObjectItem(root, "enabled_toys"); cJSON_IsArray(arr)) {
        std::vector<std::string> list;
        cJSON* item = nullptr;
        cJSON_ArrayForEach(item, arr) {
            if (cJSON_IsString(item) && item->valuestring[0]) {
                list.emplace_back(item->valuestring);
            }
        }
        if (!list.empty()) {
            SettingsStore::GetInstance().SetEnabledToys(list);
            EggoManager::GetInstance().ShowToast("抽屉列表已更新", 1.4f);
        }
    }
    cJSON_Delete(root);
    return SendJson(req, R"({"ok":true})");
}

esp_err_t EggoWebServer::HandleGetWheel(httpd_req_t* req) {
    return SendJson(req, SettingsStore::GetInstance().WheelGroupsToJson());
}

esp_err_t EggoWebServer::HandlePostWheel(httpd_req_t* req) {
    std::string body = ReadRequestBody(req);
    cJSON* root = cJSON_Parse(body.c_str());
    if (!root) return SendJson(req, R"({"ok":false})", "400 Bad Request");

    bool ok = SettingsStore::GetInstance().UpdateWheelGroupsFromJson(root);
    cJSON_Delete(root);
    if (ok) {
        EggoManager::GetInstance().ShowToast("转盘题库已更新", 1.4f);
    }
    return SendJson(req, ok ? R"({"ok":true})" : R"({"ok":false})");
}

esp_err_t EggoWebServer::HandlePostAction(httpd_req_t* req) {
    std::string body = ReadRequestBody(req);
    cJSON* root = cJSON_Parse(body.c_str());
    if (!root) return SendJson(req, R"({"ok":false})", "400 Bad Request");

    auto* act = cJSON_GetObjectItem(root, "action");
    bool ok = false;
    if (cJSON_IsString(act)) {
        std::string a = act->valuestring;
        if (a == "rehatch") {
            EggoManager::GetInstance().TriggerRehatch();
            ok = true;
        } else if (a == "preview_hatching") {
            EggoManager::GetInstance().PreviewHatching();
            ok = true;
        } else if (a == "set_mood") {
            auto* m = cJSON_GetObjectItem(root, "mood");
            if (cJSON_IsString(m)) {
                ok = EggoManager::GetInstance().SetPetMood(m->valuestring, 6000);
            }
        } else if (a == "interact") {
            auto* sub = cJSON_GetObjectItem(root, "cmd");
            auto* val = cJSON_GetObjectItem(root, "value");
            if (cJSON_IsString(sub)) {
                std::string dummy;
                ok = EggoManager::GetInstance().InteractWithToy(
                    sub->valuestring, cJSON_IsNumber(val) ? val->valueint : 1, dummy);
            }
        } else if (a == "gravity") {
            auto* preset = cJSON_GetObjectItem(root, "preset");
            if (cJSON_IsString(preset)) {
                ok = EggoManager::GetInstance().SetGravityPreset(preset->valuestring);
            }
        } else if (a == "open_toy") {
            auto* tid = cJSON_GetObjectItem(root, "toy_id");
            if (cJSON_IsString(tid)) {
                ok = EggoManager::GetInstance().SwitchToToy(tid->valuestring);
            }
        } else if (a == "reboot") {
            ok = true;
            Application::GetInstance().Schedule([]() { Application::GetInstance().Reboot(); });
        }
    }
    cJSON_Delete(root);
    return SendJson(req, ok ? R"({"ok":true})" : R"({"ok":false})");
}

esp_err_t EggoWebServer::HandleGetScreenshot(httpd_req_t* req) {
    constexpr size_t kTotalBytes = kScreenWidth * kScreenHeight * sizeof(uint16_t);
    uint16_t* snap = static_cast<uint16_t*>(
        heap_caps_malloc(kTotalBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (snap == nullptr) {
        return SendJson(req, R"({"ok":false,"error":"oom"})", "503 Service Unavailable");
    }
    if (!EggoManager::GetInstance().CaptureScreenshot(snap, 1000)) {
        heap_caps_free(snap);
        return SendJson(req, R"({"ok":false,"error":"timeout"})", "503 Service Unavailable");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    constexpr size_t kChunk = 16384;
    const char* ptr = reinterpret_cast<const char*>(snap);
    esp_err_t err = ESP_OK;
    for (size_t off = 0; off < kTotalBytes; off += kChunk) {
        size_t len = std::min(kChunk, kTotalBytes - off);
        err = httpd_resp_send_chunk(req, ptr + off, static_cast<ssize_t>(len));
        if (err != ESP_OK) break;
    }
    heap_caps_free(snap);
    if (err != ESP_OK) return err;
    return httpd_resp_send_chunk(req, nullptr, 0);
}

}  // namespace eggo
