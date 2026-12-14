import {settingsFrame, settingsSelect, syncSettingsControlBusy, syncSettingsSelect,settingsReset,settingsColor,syncSettingsColor,settingsGroup} from "./settings-frame.js";
import {settingsRange,syncSettingsRange} from "./settings-range.js";
import { t } from "./localization.js";
import {glassSettingsSection} from "./glass-settings.js";
const styles=()=>[["welfare",t("样式一","Style 1")],["mond",t("样式二","Style 2")],["insideDream",t("样式三","Style 3")],["simple",t("样式四","Style 4")],["largeDate",t("样式五","Style 5")],["analogClassic",t("时钟·经典","Clock · Classic")],["digitalCard",t("时钟·数字","Clock · Digital")],["analogMinimal",t("时钟·简约","Clock · Minimal")],["analogSquare",t("时钟·方形","Clock · Square")],["cityCard",t("时钟·城市","Clock · City")]];
const cards=["analogClassic","digitalCard","analogMinimal","analogSquare","cityCard"];
const materials=()=>[["none",t("无材质","No material")],["liquid-glass",t("液态玻璃","Liquid glass")],["frosted-glass",t("磨砂玻璃","Frosted glass")],["acrylic",t("亚克力材质","Acrylic")]];
const fontOptions=clock=>{
  const groupTag=group=>group==="custom"?t("自定义","Custom"):group==="bundled"?t("内置","Built-in"):t("系统","System");
  const list=[["",t("跟随样式默认","Style default")]];
  const seen=new Set([""]);
  for(const item of Array.isArray(clock?.fonts)?clock.fonts:[]) {
    if(!item?.family||seen.has(item.family))continue;
    seen.add(item.family);
    list.push([item.family,`${groupTag(item.group)} · ${item.family}`]);
  }
  const current=typeof clock?.font==="string"?clock.font:"";
  if(current&&!seen.has(current))list.push([current,`${t("自定义","Custom")} · ${current}`]);
  return list;
};
const fontRow=state=>{
  const busy=state.status==="saving",clock=state.clock;
  const button=(action,label)=>`<button type="button" class="settings-reset-button clock-position-button" data-action="${action}" ${busy?"disabled":""}><span class="settings-reset-button__label">${label}</span></button>`;
  return `<div class="setting-row clock-font-row"><div><label for="clock-font">${t("时钟字体","Clock font")}</label><p>${t("支持内置艺术字、系统字体，或将 .ttf/.otf 放入 Data/fonts/ 后点击刷新。","Use built-in, system, or custom .ttf/.otf files placed in Data/fonts/.")}</p></div><div class="clock-font-controls">${settingsSelect("clock-font",t("时钟字体","Clock font"),clock.font??"",fontOptions(clock),busy)}<div class="clock-font-actions">${button("clock-fonts-folder",t("字体目录","Fonts folder"))}${button("clock-fonts-refresh",t("刷新字体","Refresh"))}</div></div></div>`;
};
const materialRow=state=>`<div class="setting-row"><label for="clock-material">${t("材质设置","Material")}</label>${settingsSelect("clock-material",t("材质设置","Material"),state.clock.material??"none",materials(),state.status==="saving")}</div>`;
const clockColor=clock=>"#"+(clock.color??0xffffff).toString(16).padStart(6,"0");
const positionText=clock=>`X ${clock.x??0} · Y ${clock.y??0}`;
const cardSizeText=clock=>Number.isInteger(clock.width) && Number.isInteger(clock.height) ? `${clock.width} × ${clock.height}` : "";
// What the right-click menu used to hold: the size, the place and the colour.
function layoutRows(state) {
  const busy=state.status==="saving",clock=state.clock;
  const button=(action,label)=>`<button type="button" class="settings-reset-button clock-position-button" data-action="${action}" ${busy?"disabled":""}><span class="settings-reset-button__label">${label}</span></button>`;
  return settingsGroup(
    `<div class="setting-row">${settingsRange("clock-scale",t("大小","Size"),clock.scale??100,40,300,"%",busy,"clock","scale")}</div>`+
    `<div class="setting-row" data-clock-card-size${cards.includes(clock.style)?"":" hidden"}><div>${t("卡片尺寸","Card dimensions")}<p>${t("拖动桌面卡片的左右边调整宽度，上下边调整高度。","Drag the left or right edge to change the width, or the top or bottom edge to change the height.")}</p></div><output data-clock-card-dimensions>${cardSizeText(clock)}</output></div>`+
    `<div class="setting-row"><label>${t("位置","Position")}</label><div class="clock-position"><span class="clock-position__value" data-clock-position>${positionText(clock)}</span>${button("clock-position",t("输入坐标","Enter coordinates"))}${button("clock-center",t("居中","Center"))}${button("clock-centerHorizontal",t("水平居中","Center horizontally"))}</div></div>`+
    settingsColor("clock-color",t("组件颜色","Component color"),clockColor(clock),busy),t("大小与位置","Size and position"));
}
function clockStatus(state) {
  if(state.status === "error") return state.error === "runtime" ? t("桌面时钟启动失败，请检查字体和安装文件","Could not start the desktop clock. Check the fonts and installation files.") : state.error === "rollback" ? t("时钟恢复失败，请重新启用组件","Could not restore the clock. Enable the widget again.") : t("保存失败，已恢复此前设置，请重试","Could not save. Previous settings restored. Please try again.");
  return {loading:t("正在读取设置...","Loading settings..."),unavailable:t("桌面宿主未连接，设置未保存","Desktop host disconnected. Settings were not saved.")}[state.status] || "";
}
export function clockPage(state,tab="settings") {
  const description=t("在桌面显示时间，提供五种样式和五种卡片时钟。样式一至样式五在 100% 大小时与天气等组件同为 400×190 的长条。样式四、样式五显示时、分、秒，默认白色，可通过组件颜色自行调整：样式四在时间上方显示日期和星期，样式五在大号时间下方显示日期。","Display the time on your desktop in five styles and five card clocks. At 100% size, styles 1–5 are the same 400×190 strip as the weather widget. Styles 4 and 5 include seconds and default to white, with a customizable Widget color: style 4 places the date and weekday above the time, style 5 places the date below a large time display.");
  const body=tab === "settings" ? `<div class="setting-row"><label for="clock-style">${t("时间样式","Clock style")}</label>${settingsSelect("clock-style",t("时间样式","Clock style"),state.clock.style,styles(),state.status==="saving")}</div>${fontRow(state)}${materialRow(state)}${layoutRows(state)}${glassSettingsSection("clock")}${settingsReset('reset',state.status==="saving",{currentStyle:true})}` : `<div class="settings-details"><h3>${t("功能说明","About this widget")}</h3><p>${description}</p><p>${t("组件可独立启用，桌面位置随拖拽保存。退出 Lume 时，组件会一同关闭。","Enable the widget independently. Its position is saved when dragged. The widget closes when you exit Lume.")}</p></div>`;
  return settingsFrame({title:t("时间","Clock"),description,tab,body,status:clockStatus(state),error:state.status==="error",scope:"clock"});
}
export function updateClockPreview(host, style, now = new Date(), appearance = {}) {
  if (!host) return;
  const day = now.toLocaleDateString("en-US", { weekday: "long" }),
    month = now.toLocaleDateString("en-US", { month: "long" }),
    date = String(now.getDate()).padStart(2, "0");
  const time = `${String(now.getHours()).padStart(2, "0")}:${String(now.getMinutes()).padStart(2, "0")}`;
  host.className = "clock-preview " + style;
  host.classList.toggle("custom-color", !!appearance.customColor);
  const customFont=typeof appearance.font==="string"?appearance.font.trim():"";
  host.classList.toggle("custom-font", !!customFont);
  if(customFont) {
    const cssFont=customFont==="Futurist Fixed-width" ? '"Futurist Fixed-width", "Futurist", sans-serif' : `"${customFont}", "Segoe UI", sans-serif`;
    host.style.setProperty("--clock-font", cssFont);
  } else {
    host.style.removeProperty("--clock-font");
  }
  host.style.setProperty("--clock-color", `#${(appearance.color ?? 0xffffff).toString(16).padStart(6,"0")}`);
  host.style.opacity = String((appearance.alpha ?? 255) / 255);
  if(cards.includes(style)) {
    host.innerHTML=`<div class="clock-time">${now.getHours()}:${String(now.getMinutes()).padStart(2,"0")}</div>`;
    return;
  }
  if(style === "simple" || style === "largeDate") {
    const weekday=["周日","周一","周二","周三","周四","周五","周六"][now.getDay()];
    const dateText=style === "simple" ? `${now.getMonth()+1}月${now.getDate()}日 ${weekday}` :
      `${now.getFullYear()}.${String(now.getMonth()+1).padStart(2,"0")}.${date}`;
    host.innerHTML=`<div class="clock-date">${dateText}</div><div class="clock-time">${time}:${String(now.getSeconds()).padStart(2,"0")}</div>`;
    return;
  }
  const dateText =
    style === "welfare"
      ? `${date} ${month}`
      : style === "mond"
        ? `${date}  ${month},  ${now.getFullYear()}.`
        : `${date} ${month},${now.getFullYear()}.`;
  const timeText =
    style === "mond"
      ? `- ${time} -`
      : style === "insideDream"
        ? `${String(now.getHours() % 12 || 12).padStart(2, "0")}:${String(now.getMinutes()).padStart(2, "0")}|${now.getHours() < 12 ? "AM" : "PM"}`
        : time;
  host.innerHTML = `<div class="clock-day">${day}</div><div class="clock-time">${timeText}</div><div class="clock-date">${dateText}</div>`;
}

export function syncClockControls(root, state) {
  root.querySelectorAll('[data-action="toggle"]').forEach((button) => {
    button.classList.toggle("checked", state.clock.enabled);
    button.setAttribute("aria-checked", String(state.clock.enabled));
    button.disabled = state.status === "saving";
  });
  syncSettingsSelect(root,"clock-style",state.clock.style,styles(),state.status === "saving");
  const currentFontOptions=fontOptions(state.clock);
  const fontList=root.querySelector("#clock-font-options");
  if(fontList) {
    const existing=[...fontList.querySelectorAll('[role="option"]')].map(btn=>btn.dataset.selectValue).join("\0");
    const desired=currentFontOptions.map(([k])=>k).join("\0");
    if(existing!==desired) {
      fontList.replaceChildren();
      const doc=fontList.ownerDocument;
      for(const [key,label] of currentFontOptions) {
        const btn=doc.createElement("button");
        btn.type="button";
        btn.setAttribute("role","option");
        btn.dataset.selectValue=key;
        btn.dataset.selectOwner="clock-font";
        btn.append(doc.createTextNode(label));
        const mark=doc.createElement("span");
        mark.setAttribute("aria-hidden","true");
        btn.append(mark);
        fontList.append(btn);
      }
    }
  }
  syncSettingsSelect(root,"clock-font",state.clock.font??"",currentFontOptions,state.status === "saving");
  syncSettingsSelect(root,"clock-material",state.clock.material??"none",materials(),state.status === "saving");
  const busy = state.status === "saving";
  syncSettingsRange(root,"clock-scale",state.clock.scale??100,40,300,"%",busy);
  const sizeRow=root.querySelector("[data-clock-card-size]");
  if (sizeRow) {
    sizeRow.hidden=!cards.includes(state.clock.style);
    sizeRow.querySelector("output").textContent=cardSizeText(state.clock);
  }
  const place = root.querySelector("[data-clock-position]"); if (place) place.textContent = positionText(state.clock);
  // Centring needs the clock on screen; the pickers only need the manager.
  for (const action of ["clock-position","clock-center","clock-centerHorizontal"]) {
    const control = root.querySelector(`[data-action="${action}"]`);
    if (control) control.disabled = busy || (action !== "clock-position" && !state.clock.running);
  }
  syncSettingsColor(root,"clock-color",clockColor(state.clock),busy);
  const reset = root.querySelector('[data-action="reset"]');
  if (reset) syncSettingsControlBusy(reset,state.status === "saving");
  const status = root.querySelector('[data-settings-scope="clock"] .status');
  if (status) {
    status.textContent = clockStatus(state);
    status.hidden = !status.textContent;
    status.setAttribute('role',state.status === 'error'?'alert':'status');
    status.classList.toggle("error", state.status === "error");
  }
  updateClockPreview(root.querySelector(".clock-preview"), state.clock.style, new Date(), state.clock);
}
