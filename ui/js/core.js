window.MSI_ON_READY = [];
  const postToNative = (payload) => {
    if (window.chrome && window.chrome.webview) {
      window.chrome.webview.postMessage(payload);
    }
  };
  window.addEventListener("error", (ev) => {
    postToNative({ type: "js_error", message: `${ev.message || "error"} @ ${ev.lineno || 0}:${ev.colno || 0}` });
  });

  const state = {
    appName: "MSI App Mirror",
    version: "0.1.0",
    versionDisplay: "v0.1.0",
    sidebarOpen: true,
    maximized: false,
    fullscreen: false,
    pinToTop: false,
    fixWindowSize: false,
    volume: 80,
    muted: false,
    airplaneMode: false,
    ecoMode: false,
    ecoSound: false,
    ecoFps: 5,
    gameControls: true,
    onScreenControls: false,
    controlsOpacity: 65,
    scheme: "Standard",
    activeCategory: "general",
    detectedCategory: "general",
    profiles: [],
    recording: false,
    recordingMacro: false,
    macroStepCount: 0,
    macroLogs: [],
    macroTab: "all",
    connected: false,
    deviceName: "",
    serial: "",
    gpuName: "Direct3D 11",
    adbAvailable: false,
    keyboardConnected: true,
    mouseConnected: true,
    viewMode: "home",
    isLandscape: false,
    mirrorDockWidth: 290,
    mirrorDockTop: 32,
    vpRect: { x: 820, y: 32, w: 290, h: 648 },
    appsLoading: false,
    appsRevision: Date.now(),
    apps: [],
    bindings: {
      name: "Standard",
      category: "general",
      builtIn: true,
      dpadEnabled: false,
      dpadX: 0.18,
      dpadY: 0.74,
      dpadRadius: 0.11,
      aim: {
        enabled: false,
        startStopVk: 112,
        startStopLabel: "F1",
        suspendVk: 88,
        suspendLabel: "X",
        x: 0.65,
        y: 0.50,
        sensX: 1.30,
        sensY: 1.70,
        tweaks: 16450,
        accel: false,
        crosshair: false,
        crosshairStyle: "Cross",
        crosshairSize: 4,
        crosshairOpacity: 40,
        crosshairColor: "#ff9900",
        fireEnabled: true,
        fireX: 0.74,
        fireY: 0.72,
        lookAroundEnabled: false,
        freeLookX: 0.78,
        freeLookY: 0.25,
        freeLookVk: 18,
        freeLookLabel: "Alt",
        showKeys: true,
      },
      taps: [],
    },
    macros: [],
    settings: null,
    batteryLevel: -1,
    batteryTempC: 0,
    speakersList: ["Windows default"],
    micsList: ["Windows default"],
    detectedEncoders: [],
    currentFps: 0,
    activePopoverId: null,
    controlsEditorOpen: false,
    isDraggingVolume: false,
    recentsOpen: false,
    recentTasks: [],
  };

  const $ = (id) => document.getElementById(id);

  // Sync dynamic hit-regions with C++ SetWindowRgn so D3D11 viewport stays 100% unoccluded
  const syncHitRegions = () => {
    const macroOpen = !$("modalMacroBackdrop").classList.contains("hidden");
    const settingsOpen = !$("modalSettingsBackdrop").classList.contains("hidden");
    const othersOpen = !$("modalOthersBackdrop").classList.contains("hidden");
    const modalFull = macroOpen || settingsOpen || othersOpen;

    const rects = [];
    if (!modalFull) {
      document.querySelectorAll("[data-hit-region]").forEach((el) => {
        if (!el.classList.contains("hidden")) {
          const r = el.getBoundingClientRect();
          if (r.width > 0 && r.height > 0) {
            rects.push({ x: r.left, y: r.top, w: r.width, h: r.height });
          }
        }
      });
    }
    postToNative({ type: "set_hit_rects", modalFull, rects });
  };

  const closeAllPopovers = () => {
    ["popMenu", "popVolume", "popGameControls", "popRecording", "popRotate", "popEco", "popSidebarOverflow"].forEach((id) => {
      const el = $(id);
      if (el) el.classList.add("hidden");
    });
    $("btnMenu").classList.remove("active");
    document.querySelectorAll(".side-btn").forEach((b) => b.classList.remove("active"));
    state.activePopoverId = null;
    syncHitRegions();
  };

  // Responsive sidebar overflow:
  // 1) Top tools collapse into (...) folder first
  // 2) Only after ALL 11 top tools are inside (...), Settings moves into (...) last
  // 3) Back, Home, Recent apps NEVER move and define minimum resize height
  const TOP_SIDE_IDS = [
    "sideFullscreen",
    "sideVolume",
    "sideGameControls",
    "sideMacro",
    "sideTrimMemory",
    "sideInstallApk",
    "sideScreenshot",
    "sideRecording",
    "sideAirplane",
    "sideRotate",
    "sideEco",
  ];

let toastTimer = null;
const tooltipEl = $("hoverTooltip");
let editorDraft = null;
let editorSelectedTapId = null;
let activeScriptTapId = null;
let listeningBindHandler = null;
