import {initialIslandState,reduceIslandState,unavailableIslandState} from './island-state.js';
import {dockAnimationDurationDefault,dockReflectionDefaults,dockSummonModeDefault,dockSummonShortcutDefault} from './dock.js';
import {initialSystemFeatureState,reduceSystemFeatureState,unavailableSystemFeatureState} from './system-feature-state.js';
export {taskbarDisplayedPreferences} from './system-feature-state.js';

const emptyWallpaperEngagement = (revision = -1) => ({
  revision,id:"",status:"idle",likes:null,downloads:null,liked:false,canLike:false,busy:false,error:"",
});
const leavingWallpaperEngagement = (state,view) => state.view==="wallpaperDetail" && view!=="wallpaperDetail"
  ? emptyWallpaperEngagement(state.wallpaperEngagement.revision) : state.wallpaperEngagement;

export const initialState = () => ({
  view: "desktopBeauty",
  history: [],
  slide: 0,
  query: "",
  clock: { enabled: false, style: "welfare", material: "none" },
  notes: { enabled: false, pending: false },
  calendar: { enabled:false,theme:"spacious",material:"frosted-glass",panelColor:"#2c2c2e",textColor:"#ffffff",highlightColor:"#0a84ff",locked:false,running:false },
  calendarStatus: "loading",
  calendarError: "",
  calendarLoadStatus: "loaded",
  reminderAvailable: null,
  calendarMaterialStatus: "inactive",
  performance: {enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,style:"1",color:"#ffffff"},
  pomodoro:{enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,style:"1",color:"#ffffff",
    focus:25,shortBreak:5,longBreak:15,rounds:4,autoStart:true,sound:true,phase:"focus",timing:false,round:1,completed:0,remaining:1500,instance:1,instances:1},
  pomodoroStatus:"loading",pomodoroError:"",pomodoroLoadStatus:"fresh",pomodoroMaterialStatus:"inactive",
  countdown:{enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,style:"1",color:"#ffffff",accent:"#ffffff",
    preset:"springFestival",title:"春节",date:0,yearly:false,mode:"down",days:0,set:false,instance:1,instances:1},
  countdownStatus:"loading",countdownError:"",countdownLoadStatus:"fresh",countdownMaterialStatus:"inactive",
  moments:{enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,style:"1",interval:8,shuffle:false,items:[],instance:1,instances:1},
  momentsStatus:"loading",momentsError:"",momentsLoadStatus:"fresh",momentsMaterialStatus:"inactive",
  performanceStatus:"loading",
  performanceError:"",
  performanceLoadStatus:"fresh",
  performanceMaterialStatus:"inactive",
  spectrum: {enabled:false,running:false,locked:false,width:880,height:120,style:"pulse",scale:100,
    pulse:{barWidth:9,barGap:1},blocks:{barWidth:4,barGap:1},waves:{barWidth:5,barGap:1}},
  spectrumStatus:"loading",
  spectrumError:"",
  spectrumLoadStatus:"fresh",
  resourceSnapshot:null,
  todayTodo:{enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190,instance:1,instances:1},
  todayTodoStatus:"loading",todayTodoError:"",todayTodoLoadStatus:"fresh",todayTodoMaterialStatus:"inactive",
  almanac: {enabled:false,running:false,locked:false,material:"frosted-glass",width:400,height:190},
  almanacStatus:"loading",
  almanacError:"",
  almanacLoadStatus:"fresh",
  almanacMaterialStatus:"inactive",
  weather: {enabled:false,running:false,locked:false,material:"frosted-glass",city:"auto",style:"1",width:400,height:190},
  weatherStatus:"loading",
  weatherError:"",
  weatherLoadStatus:"fresh",
  weatherMaterialStatus:"inactive",
  weatherData:{loading:false,error:"",hasWeather:false,cacheWriteFailed:false,systemLocation:"unknown"},
  organizer:{enabled:false,running:false,locked:false,material:"frosted-glass",width:420,height:392,title:"桌面收纳",count:0,mode:"expanded",layout:"icons",iconScale:70,iconSpacing:8,showNames:true,
    instance:1,instances:1,collectNew:true,
    collections:[{id:"default",title:"桌面收纳",enabled:false,running:false,count:0}]},
  organizerStatus:"loading",
  organizerPending:null,
  organizerError:"",
  organizerLoadStatus:"fresh",
  organizerMaterialStatus:"inactive",
  ...initialSystemFeatureState(),
  radial:{enabled:false,running:false,visible:false,material:"liquid-glass",shortcutCode:9},
  radialStatus:"loading",radialError:"",radialLoadStatus:"fresh",radialMaterialStatus:"inactive",
  dock:{enabled:false,running:false,material:"liquid-glass",reflection:false,...dockReflectionDefaults,screen:1,screenCount:1,showRunning:true,runningPreview:false,animation:false,animateRestore:true,animateLaunch:true,animateClose:true,animationDuration:dockAnimationDurationDefault,showStartMenu:true,launchpadEnabled:true,edge:'bottom',systemTray:false,showNotificationArea:true,summonEnabled:false,summonMode:dockSummonModeDefault,summonShortcutCode:dockSummonShortcutDefault,summonHotkeyRegistered:false,iconScale:100,position:50,positionMode:'center',positionOffset:0,bottomOffset:0,iconSpacing:10,launchpadScale:100,launchpadIconScale:100,pinned:0,added:0},
  dockStatus:"loading",dockError:"",dockLoadStatus:"fresh",dockMaterialStatus:"inactive",
  ...initialIslandState(),
  wallpaper:{revision:-1,status:"idle",error:"",loadStatus:"fresh",playerAvailable:false,
    catalogStatus:"idle",catalogError:"",catalog:[],library:[],likedIds:[],displays:[],
    download:{id:"",status:"idle",received:0,total:0,error:""},downloadQueue:[],pauseFullscreen:false},
  wallpaperStatus:"loading",wallpaperRequestRevision:null,wallpaperCatalogRequested:false,
  wallpaperEngagement:emptyWallpaperEngagement(),
  wallpaperAccount:{revision:-1,status:"signed-out",id:""},
  wallpaperBrowse:{local:{kind:"all",query:"",page:1},official:{kind:"video",query:"",page:1}},
  wallpaperSelection:null,wallpaperDisplay:"",wallpaperSearchPage:1,wallpaperPanel:null,wallpaperApplyTarget:"display",
  status: "loading",
  visible: true,
  fullscreen: false,
  visibilityGeneration: 0,
});
export function organizerDisplayedEnabled(state) {
  return state.organizerStatus==='saving' && typeof state.organizerPending==='boolean'
    ? state.organizerPending : state.organizer.enabled;
}
const views = [
  "home",
  "wallpaperLocal",
  "wallpaperOfficial",
  "desktopBeauty",
  "widgets",
  "clock",
  "calendar",
  "performance",
  "pomodoro",
  "countdown",
  "moments",
  "spectrum",
  "almanac",
  "todayTodo",
  "weather",
  "organizer",
  "icons",
  "taskbar",
  "minimize",
  "radial",
  "dock",
  "dynamicIsland",
  "search",
  "wallpaperDetail",
  "musicDesktop",
  "applicationSettings",
  "unavailable",
];
export function reduce(state, event) {
  const featureState=reduceIslandState(state,event) ?? reduceSystemFeatureState(state,event);
  if(featureState!==undefined)return featureState;
  switch (event.type) {
    case "wallpaper-catalog-requested":
      return {...state,wallpaperCatalogRequested:true};
    case "wallpaper-select":
      return ["local","official"].includes(event.source) && typeof event.id === "string"
        ? {...state,wallpaperSelection:{source:event.source,id:event.id},wallpaperPanel:null,
          wallpaperEngagement:state.wallpaperSelection?.source===event.source && state.wallpaperSelection?.id===event.id
            ? state.wallpaperEngagement : emptyWallpaperEngagement(state.wallpaperEngagement.revision)} : state;
    case "wallpaper-engagement-reset":
      return {...state,wallpaperEngagement:emptyWallpaperEngagement(state.wallpaperEngagement.revision)};
    case "wallpaper-like-request":
      return state.wallpaperEngagement.id===event.id && state.wallpaperEngagement.status==="ready" &&
        state.wallpaperEngagement.canLike && !state.wallpaperEngagement.busy
        ? {...state,wallpaperEngagement:{...state.wallpaperEngagement,busy:true}} : state;
    case "wallpaper-panel":
      return [null,"settings","targets"].includes(event.panel) ? {...state,wallpaperPanel:event.panel} : state;
    case "wallpaper-apply-target":
      return ["display","all"].includes(event.target) ? {...state,wallpaperApplyTarget:event.target} : state;
    case "wallpaper-display":
      return state.wallpaper.displays.some(display=>display.id === event.display)
        ? {...state,wallpaperDisplay:event.display} : state;
    case "wallpaper-filter": {
      const key=state.view === "wallpaperOfficial" ? "official" : "local";
      const current=state.wallpaperBrowse[key];
      const kind=["all","video","image"].includes(event.kind) ? event.kind : current.kind;
      const query=typeof event.query === "string" ? event.query : current.query;
      return {...state,wallpaperBrowse:{...state.wallpaperBrowse,[key]:{kind,query,page:1}}};
    }
    case "wallpaper-page": {
      if (!Number.isSafeInteger(event.page) || event.page < 1) return state;
      if (state.view === "search") return {...state,wallpaperSearchPage:event.page};
      const key=state.view === "wallpaperOfficial" ? "official" : "local";
      return {...state,wallpaperBrowse:{...state.wallpaperBrowse,[key]:{...state.wallpaperBrowse[key],page:event.page}}};
    }
    case "navigate":
      if(event.view==="musicDesktop"&&state.view==="musicDesktop")return state;
      return views.includes(event.view)
        ? {
            ...state,
            view: event.view,
            wallpaperEngagement:leavingWallpaperEngagement(state,event.view),
            history: [...state.history, state.view],
            query: event.query ?? state.query,
            wallpaperSearchPage:event.query !== undefined ? 1 : state.wallpaperSearchPage,
          }
        : state;
    case "back":
      {
        const view=state.history.at(-1) || "home";
        return {
        ...state,
        view,
        wallpaperEngagement:leavingWallpaperEngagement(state,view),
        history: state.history.slice(0, -1),
      };
      }
    case "carousel":
      return event.count > 0
        ? {
            ...state,
            slide:
              (((state.slide + event.delta) % event.count) + event.count) %
              event.count,
          }
        : state;
    case "request":
      if(event.scope==="radial")return {...state,radialStatus:"saving"};
      if(event.scope==="dock")return {...state,dockStatus:"saving"};
      if(event.scope==="wallpaper") {
        if (["refresh","refreshVideos"].includes(event.key))
          return {...state,wallpaper:{...state.wallpaper,catalogStatus:"loading",catalogError:""}};
        return {...state,wallpaperStatus:"saving",wallpaperRequestRevision:state.wallpaper.revision};
      }
      if (event.scope === "weather") return {...state,weatherStatus:"saving"};
      if (event.scope === "organizer") return {...state,organizerStatus:"saving",
        organizerPending:event.key==='enabled'&&typeof event.value==='boolean'?event.value:null};
      if (event.scope === "almanac") return {...state,almanacStatus:"saving"};
      if (event.scope === "todayTodo") return {...state,todayTodoStatus:"saving"};
      if (event.scope === "performance") return {...state,performanceStatus:"saving"};
      if (["pomodoro","countdown","moments"].includes(event.scope)) return {...state,[`${event.scope}Status`]:"saving"};
      if (event.scope === "spectrum") return {...state,spectrumStatus:"saving"};
      if (event.scope === "calendar") return { ...state, calendarStatus:"saving" };
      return { ...state, status: "saving" };
    case "unavailable":
      if(event.scope==="radial")return {...state,radialStatus:"unavailable"};
      if(event.scope==="dock")return {...state,dockStatus:"unavailable"};
      if(event.scope==="wallpaper")return {...state,wallpaperStatus:"unavailable",wallpaperRequestRevision:null,
        wallpaperEngagement:emptyWallpaperEngagement(state.wallpaperEngagement.revision)};
      if (event.scope === "weather") return {...state,weatherStatus:"unavailable"};
      if (event.scope === "organizer") return {...state,organizerStatus:"unavailable",organizerPending:null};
      if (event.scope === "almanac") return {...state,almanacStatus:"unavailable"};
      if (event.scope === "todayTodo") return {...state,todayTodoStatus:"unavailable"};
      if (event.scope === "performance") return {...state,performanceStatus:"unavailable",resourceSnapshot:null};
      if (["pomodoro","countdown","moments"].includes(event.scope)) return {...state,[`${event.scope}Status`]:"unavailable"};
      if (event.scope === "spectrum") return {...state,spectrumStatus:"unavailable"};
      if (event.scope === "calendar") return { ...state, calendarStatus:"unavailable" };
      if (event.scope === "all") return { ...state, status:"unavailable",...unavailableIslandState(),...unavailableSystemFeatureState(),radialStatus:"unavailable",dockStatus:"unavailable",calendarStatus:"unavailable",performanceStatus:"unavailable",pomodoroStatus:"unavailable",countdownStatus:"unavailable",momentsStatus:"unavailable",resourceSnapshot:null,spectrumStatus:"unavailable",almanacStatus:"unavailable",todayTodoStatus:"unavailable",weatherStatus:"unavailable",organizerStatus:"unavailable",wallpaperStatus:"unavailable",wallpaperRequestRevision:null,
        organizerPending:null,wallpaperEngagement:emptyWallpaperEngagement(state.wallpaperEngagement.revision) };
      return { ...state, status: "unavailable" };
    case "host": {
      const m = event.message;
      if(m.type==="dock-state") {
        const failed=!!m.error||m.loadStatus==="failed";
        const pending=state.dockStatus==="saving"&&m.result==="snapshot"&&!failed;
        const {enabled,running,material,reflection,systemTray,iconScale,position,bottomOffset,iconSpacing,pinned,added}=m;
        return {...state,dock:{enabled,running,material,reflection,screen:m.screen??1,screenCount:m.screenCount??1,...(m.screenNames?{screenNames:m.screenNames}:{}),
          reflectionRatio:m.reflectionRatio??dockReflectionDefaults.reflectionRatio,
          reflectionTransparency:m.reflectionTransparency??dockReflectionDefaults.reflectionTransparency,
          showRunning:m.showRunning??true,runningPreview:m.runningPreview??false,animation:m.animation??false,animateRestore:m.animateRestore??true,animateLaunch:m.animateLaunch??true,animateClose:m.animateClose??true,animationDuration:m.animationDuration??dockAnimationDurationDefault,showStartMenu:m.showStartMenu??true,launchpadEnabled:m.launchpadEnabled??true,edge:m.edge??'bottom',systemTray,showNotificationArea:m.showNotificationArea??true,summonEnabled:m.summonEnabled??false,summonMode:m.summonMode??dockSummonModeDefault,summonShortcutCode:m.summonShortcutCode??dockSummonShortcutDefault,summonHotkeyRegistered:m.summonHotkeyRegistered??false,iconScale,position,positionMode:m.positionMode??'center',positionOffset:m.positionOffset??0,bottomOffset,iconSpacing,launchpadScale:m.launchpadScale??100,launchpadIconScale:m.launchpadIconScale??100,pinned,added},
          dockError:m.error,dockLoadStatus:m.loadStatus,dockMaterialStatus:m.materialStatus,
          dockStatus:pending?"saving":failed?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
      }
      if(m.type==="radial-state") {
        const failed=!!m.error||m.loadStatus==="failed";
        const pending=state.radialStatus==="saving"&&m.result==="snapshot"&&!failed;
        const {enabled,running,visible,material,shortcutCode}=m;
        return {...state,radial:{enabled,running,visible,material,shortcutCode},
          radialError:m.error,radialLoadStatus:m.loadStatus,radialMaterialStatus:m.materialStatus,
          radialStatus:pending?"saving":failed?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
      }
      if(m.type==="wallpaper-engagement-state") {
        if(m.revision<=state.wallpaperEngagement.revision)return state;
        const {version,type,...wallpaperEngagement}=m;
        return {...state,wallpaperEngagement};
      }
      if(m.type==="account-state") {
        if(m.revision<state.wallpaperAccount.revision)return state;
        const id=m.status==="signed-in" ? m.profile.id : "";
        const changed=id!==state.wallpaperAccount.id || m.status!==state.wallpaperAccount.status;
        return {...state,wallpaperAccount:{revision:m.revision,status:m.status,id},
          wallpaperEngagement:changed ? {...state.wallpaperEngagement,liked:false,canLike:false,busy:false}
            : state.wallpaperEngagement};
      }
      if(m.type==="wallpaper-progress") {
        const current=state.wallpaper.download;
        if(current.status!=="running" || current.id!==m.download.id ||
          m.download.received<current.received)return state;
        return {...state,wallpaper:{...state.wallpaper,download:{...m.download}}};
      }
      if(m.type==="wallpaper-state") {
        if(m.revision < state.wallpaper.revision)return state;
        if(state.wallpaper.revision<0 && (!m.catalog || !m.library))return state;
        const failed=!!m.error || m.loadStatus==="failed";
        const pending=m.status==="busy" || (state.wallpaperRequestRevision!==null &&
          m.revision<=state.wallpaperRequestRevision && !failed);
        const {version,type,...wallpaper}=m;
        const selected=m.displays.find(display=>display.id===state.wallpaperDisplay) ||
          m.displays.find(display=>display.primary) || m.displays[0];
        return {...state,wallpaper:{...wallpaper,
          catalog:m.catalog ? m.catalog.map(item=>({...item})) : state.wallpaper.catalog,
          library:m.library ? m.library.map(item=>({...item})) : state.wallpaper.library,
          likedIds:m.likedIds ? [...m.likedIds] : state.wallpaper.likedIds,
          displays:m.displays.map(display=>({...display})),download:{...m.download},
          downloadQueue:m.downloadQueue ? [...m.downloadQueue] : []},
          wallpaperStatus:failed?"error":pending?"saving":"idle",
          wallpaperRequestRevision:pending?state.wallpaperRequestRevision:null,
          wallpaperDisplay:selected?.id || ""};
      }
      if(m.type==="organizer-state") {
        const pending=state.organizerStatus==="saving"&&m.result==="snapshot";
        return {...state,organizer:{enabled:m.enabled,running:m.running,locked:m.locked,material:m.material,width:m.width,height:m.height,title:m.title,count:m.count,mode:m.mode,layout:m.layout,iconScale:m.iconScale??100,iconSpacing:m.iconSpacing??8,showNames:m.showNames??true,instance:m.instance??1,instances:m.instances??1,collectNew:m.collectNew??true,selectedCollectionId:m.selectedCollectionId??'default',collections:m.collections.map(collection=>({...collection}))},
          organizerError:m.error,organizerLoadStatus:m.loadStatus,organizerMaterialStatus:m.materialStatus,
          organizerPending:pending?state.organizerPending:null,
          organizerStatus:pending?"saving":m.error||m.loadStatus==="failed"?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
      }
      if(m.type==="weather-state") {
        const pending=state.weatherStatus==="saving"&&m.result==="snapshot";
        const {enabled,running,locked,material,width,height,city,style="1"}=m;
        return {...state,weather:{enabled,running,locked,material,width,height,city,style,instance:m.instance,instances:m.instances},
          weatherError:m.error,weatherLoadStatus:m.loadStatus,weatherMaterialStatus:m.materialStatus,
          weatherStatus:pending?"saving":m.error||m.loadStatus==="failed"?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle",
          weatherData:{loading:m.loading,error:m.weatherError,cacheWriteFailed:m.cacheWriteFailed,hasWeather:m.hasWeather,systemLocation:m.systemLocation,
            approximateLocation:m.approximateLocation??false,
            source:m.source,fetchedAt:m.fetchedAt,sourceUpdatedAt:m.sourceUpdatedAt,validAt:m.validAt,remainingDay:m.remainingDay}};
      }
      if(["pomodoro-state","countdown-state","moments-state"].includes(m.type)) {
        const scope=m.type.slice(0,-"-state".length);
        const pending=state[`${scope}Status`]==="saving" && m.result==="snapshot";
        const {version,type,materialStatus,loadStatus,error,result,saved,...values}=m;
        return {...state,[scope]:values,
          [`${scope}Error`]:error,[`${scope}LoadStatus`]:loadStatus,[`${scope}MaterialStatus`]:materialStatus,
          [`${scope}Status`]:pending?"saving":error||loadStatus==="failed"?"error":saved?"saved":loadStatus==="recovered"?"recovered":"idle"};
      }
      if(["performance-state","almanac-state","todayTodo-state"].includes(m.type)) {
        const scope=m.type==="todayTodo-state"?"todayTodo":m.type==="almanac-state"?"almanac":"performance";
        const pending=state[`${scope}Status`]==="saving" && m.result==="snapshot";
        const {enabled,running,locked,material,width,height}=m;
        const many={instance:m.instance??1,instances:m.instances??1};
        const look={...(scope==="performance"?{style:m.style,color:m.color}:scope==="todayTodo"?{color:m.color}:{}),...many};
        return {...state,[scope]:{enabled,running,locked,material,width,height,...look},
          [`${scope}Error`]:m.error,[`${scope}LoadStatus`]:m.loadStatus,[`${scope}MaterialStatus`]:m.materialStatus,
          [`${scope}Status`]:pending?"saving":m.error||m.loadStatus==="failed"?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
      }
      if (m.type === "spectrum-state") {
        const pending=state.spectrumStatus==="saving" && m.result==="snapshot";
        const {enabled,running,locked,width,height,style,scale,pulse,blocks,waves,color}=m;
        return {...state,spectrum:{enabled,running,locked,width,height,style,scale,color,instance:m.instance,instances:m.instances,pulse:{...pulse},blocks:{...blocks},waves:{...waves}},
          spectrumError:m.error,spectrumLoadStatus:m.loadStatus,
          spectrumStatus:pending?"saving":m.error||m.loadStatus==="failed"?"error":m.saved?"saved":m.loadStatus==="recovered"?"recovered":"idle"};
      }
      if (m.type === "resource-snapshot") return {...state,resourceSnapshot:m};
      if (m.type === "reminder-status") return {...state,reminderAvailable:m.available};
      if (m.type === "calendar-settings") {
        const result=m.result ?? (m.saved ? "applied" : "snapshot");
        const loadStatus=m.loadStatus ?? "loaded";
        const error=m.error || (result === "cancelled" ? state.calendarError : "");
        const pending=state.calendarStatus==="saving" && m.result==="snapshot" && !error && loadStatus!=="failed";
        return { ...state, calendar:{panelColor:'#2c2c2e',...m.calendar,instance:m.instance??1,instances:m.instances??1},calendarError:error,calendarLoadStatus:loadStatus,calendarMaterialStatus:m.materialStatus,
          calendarStatus:pending ? "saving" : error ? "error" : m.saved ? "saved" : loadStatus === "failed" ? "error" : loadStatus === "recovered-backup" ? "recovered" : "idle" };
      }
      if (m.type === "settings")
        return {
          ...state,
          clock: { ...m.clock, instance: m.instance ?? 1, instances: m.instances ?? 1 },
          status: m.saved ? "saved" : "error",
          error: m.error || "",
        };
      if (m.type === "visibility") {
        if (Number.isSafeInteger(m.generation) && m.generation < state.visibilityGeneration) return state;
        return { ...state, visible: m.visible,
          visibilityGeneration: Number.isSafeInteger(m.generation) ? m.generation : state.visibilityGeneration };
      }
      if (m.type === "window") return { ...state, fullscreen: m.fullscreen };
      return state;
    }
    default:
      return state;
  }
}
export function searchCatalog(items, query) {
  const q = query.trim().toLocaleLowerCase();
  return items.filter((item) =>
    `${item.title} ${item.description || ""}`.toLocaleLowerCase().includes(q),
  );
}
export function createVisibilityTimer(callback, delay, clock = globalThis) {
  let handle = null;
  const stop = () => {
    if (handle !== null) {
      clock.clearInterval(handle);
      handle = null;
    }
  };
  return {
    update(nativeVisible, documentVisible) {
      if (nativeVisible && documentVisible) {
        if (handle === null) handle = clock.setInterval(callback, delay);
      } else stop();
    },
    dispose: stop,
  };
}

export function createVisibilityCleanup(cleanup, acknowledge) {
  let lastAcknowledged = 0;
  return {
    acknowledge(generation) {
      if (!Number.isSafeInteger(generation) || generation < 1 || generation <= lastAcknowledged) return false;
      cleanup(generation);
      const accepted = acknowledge(generation) === true;
      if (accepted) lastAcknowledged = generation;
      return accepted;
    },
  };
}

export function createClockPreviewTimer(callback, clock = globalThis) {
  let active = false;
  const timer = createVisibilityTimer(callback, 1000, clock);
  return {
    update({ nativeVisible, documentVisible, view, tab, previewOpen }) {
      const nextActive =
        nativeVisible &&
        documentVisible &&
        view === "clock" &&
        tab === "settings" &&
        previewOpen;
      if (nextActive && !active) callback();
      active = nextActive;
      timer.update(active, true);
    },
    dispose() {
      active = false;
      timer.dispose();
    },
  };
}

export function settingsNotice(
  status,
  { hasInlineStatus = false, previousStatus, error = "" } = {},
) {
  if (hasInlineStatus) return null;
  if (status === "error") return error === "runtime" ? "桌面时钟启动失败，请检查字体和安装文件" : error === "rollback" ? "时钟恢复失败，请重新启用组件" : "保存失败，已恢复此前设置，请重试";
  if (status === "unavailable") return "宿主未连接，设置未保存";
  if (status === "saved" && previousStatus === "saving")
    return "已应用并保存";
  return null;
}
