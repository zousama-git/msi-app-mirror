(() => {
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
            const pad = 4;
            rects.push({
              x: Math.max(0, r.left - pad),
              y: Math.max(0, r.top - pad),
              w: r.width + pad * 2,
              h: r.height + pad * 2,
            });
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

  const triggerSideItem = (btn, anchorForPopover) => {
    const act = btn.getAttribute("data-action");
    const pop = btn.getAttribute("data-popover");
    if (pop) {
      openPopover(pop, anchorForPopover || btn);
    } else if (act === "open_macro_manager") {
      closeAllPopovers();
      $("modalMacroBackdrop").classList.remove("hidden");
      postToNative({ type: "focus_webview" });
      renderMacros();
      syncHitRegions();
    } else if (act === "open_settings") {
      closeAllPopovers();
      openSettingsModal();
    } else if (act) {
      closeAllPopovers();
      postToNative({ type: act });
    }
  };

  const layoutSidebarOverflow = () => {
    if (state.fullscreen || !state.sidebarOpen) return;
    const sidebarH = $("sidebar").clientHeight || (window.innerHeight - 32);
    const totalSlots = Math.max(4, Math.floor((sidebarH - 6) / 32));
    const settingsBtn = $("sideSettings");
    const overflowBtn = $("sideOverflowBtn");

    if (totalSlots >= 15) {
      TOP_SIDE_IDS.forEach((id) => $(id).classList.remove("hidden"));
      settingsBtn.classList.remove("hidden");
      overflowBtn.classList.add("hidden");
      $("overflowList").innerHTML = "";
      return;
    }

    // Reserve 3 bottom nav slots (Back, Home, Recents) + 1 slot for (...)
    const remaining = Math.max(0, totalSlots - 4);
    const settingsOverflowed = (remaining === 0);
    const topVisibleCount = settingsOverflowed ? 0 : Math.min(TOP_SIDE_IDS.length, remaining - 1);

    const overflowedBtns = [];
    TOP_SIDE_IDS.forEach((id, idx) => {
      const btn = $(id);
      const visible = idx < topVisibleCount;
      btn.classList.toggle("hidden", !visible);
      if (!visible) overflowedBtns.push(btn);
    });

    settingsBtn.classList.toggle("hidden", settingsOverflowed);
    if (settingsOverflowed) {
      overflowedBtns.push(settingsBtn); // Move Settings LAST after all other functions are gone
    }

    overflowBtn.classList.toggle("hidden", overflowedBtns.length === 0);

    const listEl = $("overflowList");
    listEl.innerHTML = "";
    overflowedBtns.forEach((srcBtn, idx) => {
      if (srcBtn.id === "sideSettings" && idx > 0) {
        const div = document.createElement("div");
        div.className = "overflow-divider";
        listEl.appendChild(div);
      }
      const row = document.createElement("button");
      row.className = "overflow-row";
      const svgClone = srcBtn.querySelector("svg:not(.hidden)") || srcBtn.querySelector("svg");
      if (svgClone) row.appendChild(svgClone.cloneNode(true));
      const span = document.createElement("span");
      span.textContent = srcBtn.getAttribute("data-tip") || "";
      row.appendChild(span);
      row.addEventListener("click", (e) => {
        e.stopPropagation();
        triggerSideItem(srcBtn, overflowBtn);
      });
      listEl.appendChild(row);
    });
  };

  const openPopover = (popId, anchorBtn) => {
    if (state.activePopoverId === popId) {
      closeAllPopovers();
      return;
    }
    closeAllPopovers();
    hideTooltip();

    const pop = $(popId);
    if (!pop) return;
    pop.classList.remove("hidden");
    anchorBtn.classList.add("active");
    state.activePopoverId = popId;

    const btnRect = anchorBtn.getBoundingClientRect();
    if (popId === "popMenu") {
      // Align right edge of Menu dropdown with right edge of Menu button (matches MSI screenshot)
      const leftPx = Math.max(4, btnRect.right - pop.offsetWidth);
      pop.style.left = `${leftPx}px`;
      pop.style.top = `${btnRect.bottom}px`;
    } else {
      const maxTop = window.innerHeight - pop.offsetHeight - 6;
      const topPx = Math.max(34, Math.min(btnRect.top, maxTop));
      pop.style.top = `${topPx}px`;
    }
    syncHitRegions();
  };

  // Hover Tooltip
  const tooltipEl = $("hoverTooltip");
  const showTooltip = (btn) => {
    const tip = btn.getAttribute("data-tip");
    if (!tip || state.activePopoverId) return;
    tooltipEl.textContent = tip;
    tooltipEl.classList.remove("hidden");

    const r = btn.getBoundingClientRect();
    if (btn.closest(".sidebar")) {
      tooltipEl.style.top = `${Math.max(34, r.top + (r.height - tooltipEl.offsetHeight) / 2)}px`;
      tooltipEl.style.left = `${r.left - tooltipEl.offsetWidth - 6}px`;
    } else {
      tooltipEl.style.top = `${r.bottom + 4}px`;
      tooltipEl.style.left = `${Math.min(window.innerWidth - tooltipEl.offsetWidth - 4, Math.max(4, r.left))}px`;
    }
    syncHitRegions();
  };

  const hideTooltip = () => {
    if (!tooltipEl.classList.contains("hidden")) {
      tooltipEl.classList.add("hidden");
      syncHitRegions();
    }
  };

  document.querySelectorAll("[data-tip]").forEach((btn) => {
    btn.addEventListener("mouseenter", () => showTooltip(btn));
    btn.addEventListener("mouseleave", hideTooltip);
  });

  // Toast Notification
  let toastTimer = null;
  const showToast = (text) => {
    const t = $("toastPill");
    t.textContent = text;
    t.classList.remove("hidden");
    syncHitRegions();
    if (toastTimer) clearTimeout(toastTimer);
    toastTimer = setTimeout(() => {
      t.classList.add("hidden");
      syncHitRegions();
    }, 3200);
  };

  const setSwitchState = (el, checked, disabled = false) => {
    el.classList.toggle("active", !!checked);
    el.classList.toggle("disabled", !!disabled);
    el.setAttribute("aria-checked", checked ? "true" : "false");
  };

  // On-screen HUD keys & crosshair are rendered natively via click-through WS_EX_TRANSPARENT HWND
  const renderKeyBadges = () => {
    const container = $("hudKeyBadges");
    if (container) {
      container.innerHTML = "";
      container.classList.add("hidden");
    }
  };

  // Render Macro Manager List / Recent / Logs / Empty State
  const updateMacroHud = () => {
    const hud = $("macroRecordingHud");
    if (!hud) return;
    hud.classList.toggle("hidden", !state.recordingMacro);
    if (state.recordingMacro) {
      $("macroHudText").textContent = `Recording macro \u2022 ${state.macroStepCount || 0} steps`;
    }
  };

  const renderMacros = () => {
    updateMacroHud();
    const query = ($("inputMacroSearch").value || "").trim().toLowerCase();
    const tab = state.macroTab || "all";

    $("macroRecDot").classList.toggle("recording", state.recordingMacro);
    $("macroRecBtnLabel").textContent = state.recordingMacro ? "Stop recording" : "Record new macro";

    const wrap = $("macroRowsContainer");
    if (tab === "logs") {
      const logs = (state.macroLogs || []).slice().reverse().filter((l) => !query || l.toLowerCase().includes(query));
      if (logs.length === 0) {
        $("macroEmptyView").classList.remove("hidden");
        $("macroListView").classList.add("hidden");
      } else {
        $("macroEmptyView").classList.add("hidden");
        $("macroListView").classList.remove("hidden");
        wrap.innerHTML = "";
        logs.forEach((line) => {
          const row = document.createElement("div");
          row.className = "macro-row-item";
          row.style.fontFamily = "Consolas, monospace";
          row.style.fontSize = "11px";
          row.style.color = "#C8CDD6";
          row.textContent = line;
          wrap.appendChild(row);
        });
      }
      return;
    }

    let list = (state.macros || []).filter((m) => !query || m.name.toLowerCase().includes(query));
    if (tab === "recent") {
      list = list.slice().reverse().slice(0, 10);
    }

    if (list.length === 0) {
      $("macroEmptyView").classList.remove("hidden");
      $("macroListView").classList.add("hidden");
    } else {
      $("macroEmptyView").classList.add("hidden");
      $("macroListView").classList.remove("hidden");
      wrap.innerHTML = "";
      list.forEach((m) => {
        const row = document.createElement("div");
        row.className = "macro-row-item";

        const infoDiv = document.createElement("div");
        const titleEl = document.createElement("strong");
        titleEl.textContent = m.name;
        const subEl = document.createElement("div");
        subEl.style.fontSize = "10.5px";
        subEl.style.color = "#8D93A0";
        subEl.textContent = `${m.stepCount || (m.steps ? m.steps.length : 0)} events \u2022 ${m.createdAt || ""}`;
        infoDiv.appendChild(titleEl);
        infoDiv.appendChild(subEl);

        const acts = document.createElement("div");
        acts.className = "macro-row-actions";

        const btnRename = document.createElement("button");
        btnRename.className = "mini-act-btn";
        btnRename.textContent = "Rename";
        btnRename.addEventListener("click", () => {
          if (infoDiv.querySelector("input")) return;
          const inp = document.createElement("input");
          inp.type = "text";
          inp.className = "msi-input";
          inp.style.width = "160px";
          inp.style.height = "22px";
          inp.value = m.name;
          titleEl.replaceWith(inp);
          inp.focus();
          inp.select();
          const commit = () => {
            const next = inp.value.trim();
            if (next && next !== m.name) {
              postToNative({ type: "macro_rename", id: m.id, name: next });
            } else {
              renderMacros();
            }
          };
          inp.addEventListener("keydown", (ke) => {
            if (ke.key === "Enter") commit();
            else if (ke.key === "Escape") renderMacros();
          });
          inp.addEventListener("blur", commit);
        });

        const btnPlay = document.createElement("button");
        btnPlay.className = "mini-act-btn";
        btnPlay.innerHTML = "&#9654; Play";
        btnPlay.addEventListener("click", () => postToNative({ type: "macro_play", id: m.id }));

        const btnExport = document.createElement("button");
        btnExport.className = "mini-act-btn";
        btnExport.textContent = "Export";
        btnExport.addEventListener("click", () => {
          const blob = new Blob([JSON.stringify(m, null, 2)], { type: "application/json" });
          const a = document.createElement("a");
          a.href = URL.createObjectURL(blob);
          a.download = `${m.name.replace(/\s+/g, "_")}.json`;
          a.click();
        });

        const btnDel = document.createElement("button");
        btnDel.className = "mini-act-btn";
        btnDel.textContent = "Delete";
        btnDel.addEventListener("click", () => postToNative({ type: "macro_delete", id: m.id }));

        acts.appendChild(btnRename);
        acts.appendChild(btnPlay);
        acts.appendChild(btnExport);
        acts.appendChild(btnDel);

        row.appendChild(infoDiv);
        row.appendChild(acts);
        wrap.appendChild(row);
      });
    }
  };

  // Render Games Home (ONLY games + Others folder icon) & All Apps modal
  const createAppTile = (app, allowPinToggle = false) => {
    const tile = document.createElement("div");
    tile.className = "app-tile";

    const iconBox = document.createElement("div");
    iconBox.className = "app-icon-box";
    if (app.icon) {
      const img = document.createElement("img");
      img.src = `${app.icon}?v=${state.appsRevision}`;
      img.alt = app.label;
      img.decoding = "sync";
      img.draggable = false;
      iconBox.appendChild(img);
    } else {
      iconBox.textContent = (app.label || "?").slice(0, 2).toUpperCase();
    }

    const lbl = document.createElement("div");
    lbl.className = "app-tile-label";
    lbl.textContent = app.label;

    tile.appendChild(iconBox);
    tile.appendChild(lbl);

    if (allowPinToggle) {
      const star = document.createElement("button");
      star.className = `app-pin-star ${app.isGame ? "pinned" : ""}`;
      star.title = app.isGame ? "Shown on Home Games" : "Pin to Home Games";
      star.innerHTML = app.isGame ? "&#9733;" : "&#9734;";
      star.addEventListener("click", (e) => {
        e.stopPropagation();
        postToNative({ type: "toggle_pin_game", packageName: app.packageName });
      });
      tile.appendChild(star);
    }

    tile.addEventListener("click", () => {
      $("modalOthersBackdrop").classList.add("hidden");
      postToNative({ type: "launch_app", packageName: app.packageName });
    });
    return tile;
  };

  const renderApps = () => {
    const grid = $("homeGrid");
    grid.innerHTML = "";

    if (!state.connected) {
      $("homeHeaderBar").classList.add("hidden");
      $("homeEmptyHint").classList.remove("hidden");
      $("homeGamesCount").textContent = "0";
      $("othersTotalBadge").textContent = "0";
      $("othersGrid").innerHTML = "";
      return;
    }

    $("homeHeaderBar").classList.remove("hidden");
    $("homeEmptyHint").classList.add("hidden");

    const allApps = state.apps || [];
    const games = allApps.filter((a) => a.isGame);
    const nonGames = allApps.filter((a) => !a.isGame);

    $("homeGamesCount").textContent = String(games.length);
    $("othersTotalBadge").textContent = String(allApps.length);

    games.forEach((g) => grid.appendChild(createAppTile(g, false)));

    // Always render "Others" folder tile on Home to view all apps on phone
    const othersTile = document.createElement("div");
    othersTile.className = "app-tile";
    const folderBox = document.createElement("div");
    folderBox.className = "others-folder-box";

    const previewPool = (nonGames.length >= 4 ? nonGames : allApps).slice(0, 4);
    for (let i = 0; i < 4; i++) {
      const cell = document.createElement("div");
      cell.className = "others-mini-cell";
      if (previewPool[i] && previewPool[i].icon) {
        const img = document.createElement("img");
        img.src = `${previewPool[i].icon}?v=${state.appsRevision}`;
        img.alt = "";
        img.decoding = "sync";
        img.draggable = false;
        cell.appendChild(img);
      }
      folderBox.appendChild(cell);
    }

    const othersLbl = document.createElement("div");
    othersLbl.className = "app-tile-label";
    othersLbl.textContent = "Others";

    othersTile.appendChild(folderBox);
    othersTile.appendChild(othersLbl);
    othersTile.addEventListener("click", () => {
      $("modalOthersBackdrop").classList.remove("hidden");
      postToNative({ type: "focus_webview" });
      renderOthersGrid();
      syncHitRegions();
    });
    grid.appendChild(othersTile);

    renderOthersGrid();
  };

  const closeRecents = () => {
    if (!state.recentsOpen) return;
    state.recentsOpen = false;
    $("recentsOverlay").classList.add("hidden");
    syncHitRegions();
  };

  const renderRecentsCarousel = () => {
    const overlay = $("recentsOverlay");
    if (!state.recentsOpen || !state.vpRect || state.vpRect.w <= 0) {
      overlay.classList.add("hidden");
      return;
    }
    overlay.style.left = `${state.vpRect.x}px`;
    overlay.style.top = `${state.vpRect.y}px`;
    overlay.style.width = `${state.vpRect.w}px`;
    overlay.style.height = `${state.vpRect.h}px`;
    overlay.classList.remove("hidden");

    const carousel = $("recentsCarousel");
    carousel.innerHTML = "";
    const tasks = state.recentTasks || [];

    $("recentsEmptyMsg").classList.toggle("hidden", tasks.length > 0);
    carousel.classList.toggle("hidden", tasks.length === 0);

    tasks.forEach((task) => {
      const card = document.createElement("div");
      card.className = "recent-card";

      const head = document.createElement("div");
      head.className = "recent-card-head";

      if (task.icon) {
        const iconImg = document.createElement("img");
        iconImg.src = `${task.icon}?v=${state.appsRevision}`;
        iconImg.alt = "";
        head.appendChild(iconImg);
      }

      const title = document.createElement("span");
      title.className = "recent-card-title";
      title.textContent = task.label || task.packageName;
      head.appendChild(title);

      const closeBtn = document.createElement("button");
      closeBtn.className = "recent-card-close";
      closeBtn.title = "Close app";
      closeBtn.innerHTML = "&#10005;";
      closeBtn.addEventListener("click", (e) => {
        e.stopPropagation();
        postToNative({ type: "force_stop_app", packageName: task.packageName });
        state.recentTasks = state.recentTasks.filter((t) => t.packageName !== task.packageName);
        renderRecentsCarousel();
      });
      head.appendChild(closeBtn);

      const body = document.createElement("div");
      body.className = "recent-card-body";
      if (task.icon) {
        const bigIcon = document.createElement("img");
        bigIcon.src = `${task.icon}?v=${state.appsRevision}`;
        bigIcon.alt = task.label;
        body.appendChild(bigIcon);
      }
      const hint = document.createElement("span");
      hint.className = "recent-card-hint";
      hint.textContent = "Tap to open";
      body.appendChild(hint);

      card.appendChild(head);
      card.appendChild(body);
      card.addEventListener("click", () => {
        closeRecents();
        postToNative({ type: "launch_app", packageName: task.packageName });
      });
      carousel.appendChild(card);
    });
    syncHitRegions();
  };

  const updateVolumeUi = (vol, muted) => {
    const effective = muted ? 0 : vol;
    const slider = $("sliderVolume");
    if (!state.isDraggingVolume) {
      slider.value = effective;
    }
    slider.style.setProperty("--vol-pct", `${effective}%`);
    $("btnMuteToggle").textContent = muted ? "Unmute" : "Mute";
    $("iconSideVolOn").classList.toggle("hidden", muted);
    $("iconSideVolMute").classList.toggle("hidden", !muted);
  };

  const renderOthersGrid = () => {
    const query = ($("inputOthersSearch").value || "").trim().toLowerCase();
    const list = (state.apps || []).filter(
      (a) => !query || a.label.toLowerCase().includes(query) || a.packageName.toLowerCase().includes(query)
    );
    const othersGrid = $("othersGrid");
    othersGrid.innerHTML = "";
    list.forEach((app) => othersGrid.appendChild(createAppTile(app, true)));
  };

  const updateViewportOverlays = () => {
    const vp = state.vpRect || { x: 0, y: 32, w: 0, h: 0 };
    const fpsEl = $("viewportFpsBadge");
    const recEl = $("mirrorRecIndicator");
    const crossEl = $("hudAimCrosshair");
    const showFps = state.connected && vp.w > 40 && vp.h > 40 && !(state.settings && state.settings.showFps === false);

    fpsEl.classList.toggle("hidden", !showFps);
    if (showFps) {
      let badgeTxt = `FPS  ${state.currentFps || 0}`;
      if (state.settings && state.settings.monitorBattery && state.batteryLevel >= 0) {
        badgeTxt += `  |  ${state.batteryLevel}% ${Number(state.batteryTempC || 0).toFixed(1)}\u00B0C`;
      }
      fpsEl.textContent = badgeTxt;
      fpsEl.style.left = `${Math.round(vp.x)}px`;
      const badgeH = fpsEl.offsetHeight || 20;
      fpsEl.style.top = `${Math.max(0, Math.round(vp.y + vp.h - badgeH))}px`;
    }

    const showRec = state.connected && !!state.recording && vp.w > 40 && vp.h > 40;
    recEl.classList.toggle("hidden", !showRec);
    if (showRec) {
      recEl.style.left = `${Math.round(vp.x + 10)}px`;
      recEl.style.top = `${Math.round(vp.y + 10)}px`;
    }

    if (crossEl) {
      crossEl.classList.add("hidden");
    }
  };

  const updateGameControlsPopover = () => {
    setSwitchState($("swGameControls"), state.gameControls);
    setSwitchState($("swOnScreenControls"), state.onScreenControls, !state.gameControls);
    const opSlider = $("sliderOpacity");
    opSlider.value = state.controlsOpacity;
    opSlider.disabled = !(state.gameControls && state.onScreenControls);
    opSlider.style.setProperty("--op-pct", `${state.controlsOpacity}%`);

    const schemeSel = $("selectScheme");
    const profiles = (state.profiles && state.profiles.length > 0)
      ? state.profiles
      : [{ name: "Standard" }];
    const curScheme = state.scheme || (state.bindings && state.bindings.name) || "Standard";
    schemeSel.innerHTML = "";
    profiles.forEach((p) => {
      const opt = document.createElement("option");
      opt.value = p.name;
      opt.textContent = p.name;
      schemeSel.appendChild(opt);
    });
    schemeSel.value = curScheme;

    const aim = (state.bindings && state.bindings.aim) || {};
    const cat = state.detectedCategory || state.activeCategory || (state.bindings && state.bindings.category) || "general";
    const isFps = cat === "fps" || !!aim.enabled || (curScheme || "").toLowerCase().includes("aim");
    const sensBlock = $("gcSensitivityBlock");
    if (sensBlock) {
      sensBlock.classList.toggle("hidden", !isFps);
      if (document.activeElement !== $("inputQuickSensX")) {
        $("inputQuickSensX").value = Number(aim.sensX ?? 1.30).toFixed(2);
      }
      if (document.activeElement !== $("inputQuickSensY")) {
        $("inputQuickSensY").value = Number(aim.sensY ?? 1.70).toFixed(2);
      }
    }
  };

  // Apply State from C++
  const applyState = () => {
    $("appTitleText").textContent = state.appName || "MSI App Mirror";
    $("appVersionText").textContent = state.versionDisplay || `v${state.version}`;
    $("aboutVerStr").textContent = state.versionDisplay || `v${state.version}`;

    const useMsiCursor = !(state.settings && state.settings.cursorStyle === "system");
    document.body.classList.toggle("msi-cursor", useMsiCursor);

    $("topbar").classList.toggle("hidden", state.fullscreen);
    $("sidebar").classList.toggle("hidden", state.fullscreen || !state.sidebarOpen);

    document.documentElement.style.setProperty("--mirror-dock-w", `${state.mirrorDockWidth || 290}px`);
    document.documentElement.style.setProperty("--mirror-dock-top", `${state.mirrorDockTop || 32}px`);
    const isHome = !state.fullscreen && state.viewMode !== "mirror";
    const gamesPaneW = window.innerWidth - (state.sidebarOpen ? 32 : 0) - (state.mirrorDockWidth || 290);
    $("homeLauncher").classList.toggle("hidden", !isHome);
    $("homeLauncher").classList.toggle("no-sidebar", !state.sidebarOpen);
    $("homeLauncher").classList.toggle("compact-games", isHome && (state.isLandscape || gamesPaneW < 290));

    updateViewportOverlays();
    updateMacroHud();

    // Top bar Back/Home/Recent apps: ALWAYS enabled
    $("topbarNav").classList.remove("dimmed");

    // Sidebar open/close chevron & tooltip
    $("iconChevronClose").classList.toggle("hidden", !state.sidebarOpen);
    $("iconChevronOpen").classList.toggle("hidden", state.sidebarOpen);
    $("btnSidebarToggle").setAttribute("data-tip", state.sidebarOpen ? "Close sidebar" : "Open sidebar");

    // Maximize / Restore icon + Fix window size lock
    $("iconMaximize").classList.toggle("hidden", state.maximized);
    $("iconRestore").classList.toggle("hidden", !state.maximized);
    $("btnMaximize").setAttribute("data-tip", state.maximized ? "Restore" : "Maximise");
    $("btnMaximize").classList.toggle("disabled", state.fixWindowSize);

    // Menu switches
    setSwitchState($("swPinToTop"), state.pinToTop);
    setSwitchState($("swFixWindowSize"), state.fixWindowSize);

    // Volume ("Mute" / "Unmute" ONLY)
    updateVolumeUi(state.volume, state.muted);

    // Airplane Mode amber square state
    $("sideAirplane").classList.toggle("airplane-on", state.airplaneMode);

    // Eco Mode state
    $("sideEco").classList.toggle("eco-active", state.ecoMode);
    setSwitchState($("swEcoMode"), state.ecoMode);
    setSwitchState($("swEcoSound"), state.ecoSound, !state.ecoMode);
    $("inputEcoFps").value = String(state.ecoFps);
    $("inputEcoFps").disabled = !state.ecoMode;

    // Game controls state
    updateGameControlsPopover();

    // Recording state
    $("recBadgeDot").classList.toggle("hidden", !state.recording);
    $("btnStartRecording").textContent = state.recording ? "Stop Recording" : "Start Recording";
    $("recSubText").textContent = state.recording ? "Recording in progress..." : "Record your current gameplay";

    // Settings status (Wired USB only + Keyboard/Mouse connected pills)
    if (state.connected) {
      $("setDeviceStatus").textContent = `Connected via USB: ${state.deviceName || state.serial}`;
    } else {
      $("setDeviceStatus").textContent = "Waiting for Wired USB ADB device...";
    }
    $("setAdbStatus").textContent = state.adbAvailable ? "ADB Ready" : "ADB Not Found";
    $("setGpuName").textContent = state.gpuName || "Direct3D 11";

    if (!$("modalSettingsBackdrop").classList.contains("hidden")) {
      syncSettingsToUi();
    }

    layoutSidebarOverflow();
    renderApps();
    renderRecentsCarousel();
    renderKeyBadges();
    renderMacros();
    if (state.controlsEditorOpen && typeof renderControlsEditor === "function") {
      renderControlsEditor();
    }
    syncHitRegions();
  };

  // Titlebar Drag & Double-Click Maximize
  [$("titlebarSpacer"), $("brandDragArea")].forEach((el) => {
    el.addEventListener("mousedown", (e) => {
      if (e.button === 0) {
        closeAllPopovers();
        postToNative({ type: "window_drag" });
      }
    });
    el.addEventListener("dblclick", () => {
      postToNative({ type: "window_maximize_toggle" });
    });
  });

  // Direct Action Buttons
  document.querySelectorAll("[data-action]").forEach((btn) => {
    btn.addEventListener("click", (e) => {
      e.stopPropagation();
      const act = btn.getAttribute("data-action");
      hideTooltip();
      closeAllPopovers();
      if (act === "nav_home" || act === "nav_back") {
        closeRecents();
      }
      if (act === "open_macro_manager") {
        $("modalMacroBackdrop").classList.remove("hidden");
        postToNative({ type: "focus_webview" });
        renderMacros();
        syncHitRegions();
      } else if (act === "open_settings") {
        openSettingsModal();
      } else {
        postToNative({ type: act });
      }
    });
  });

  // Menu, Sidebar Overflow (...), & Popover Triggers
  $("btnMenu").addEventListener("click", (e) => {
    e.stopPropagation();
    openPopover("popMenu", $("btnMenu"));
  });

  $("sideOverflowBtn").addEventListener("click", (e) => {
    e.stopPropagation();
    openPopover("popSidebarOverflow", $("sideOverflowBtn"));
  });

  document.querySelectorAll("[data-popover]").forEach((btn) => {
    btn.addEventListener("click", (e) => {
      e.stopPropagation();
      openPopover(btn.getAttribute("data-popover"), btn);
    });
  });

  // Menu Switches
  $("rowPinToTop").addEventListener("click", () => {
    postToNative({ type: "set_pin_to_top", value: !state.pinToTop });
  });
  $("rowFixWindowSize").addEventListener("click", () => {
    postToNative({ type: "set_fix_window_size", value: !state.fixWindowSize });
  });

  // Volume Popover Controls
  $("sliderVolume").addEventListener("mousedown", () => { state.isDraggingVolume = true; });
  window.addEventListener("mouseup", () => { state.isDraggingVolume = false; });
  $("sliderVolume").addEventListener("input", (e) => {
    const vol = parseInt(e.target.value, 10) || 0;
    state.volume = vol;
    state.muted = (vol === 0);
    updateVolumeUi(vol, state.muted);
    postToNative({ type: "set_volume", volume: vol, muted: state.muted, commit: false, syncUi: false });
  });
  $("sliderVolume").addEventListener("change", (e) => {
    state.isDraggingVolume = false;
    const vol = parseInt(e.target.value, 10) || 0;
    state.volume = vol;
    state.muted = (vol === 0);
    updateVolumeUi(vol, state.muted);
    postToNative({ type: "set_volume", volume: vol, muted: state.muted, commit: true, syncUi: true });
  });
  $("btnMuteToggle").addEventListener("click", () => {
    const nextMuted = !state.muted;
    const nextVol = (!nextMuted && (state.volume || 0) <= 0) ? 50 : (state.volume ?? 80);
    state.muted = nextMuted;
    state.volume = nextVol;
    updateVolumeUi(nextVol, nextMuted);
    postToNative({ type: "set_volume", volume: nextVol, muted: nextMuted, commit: true, syncUi: true });
  });
  $("btnVolIconMute").addEventListener("click", () => {
    const nextMuted = !state.muted;
    const nextVol = (!nextMuted && (state.volume || 0) <= 0) ? 50 : (state.volume ?? 80);
    state.muted = nextMuted;
    state.volume = nextVol;
    updateVolumeUi(nextVol, nextMuted);
    postToNative({ type: "set_volume", volume: nextVol, muted: nextMuted, commit: true, syncUi: true });
  });

  // Game Controls Popover (Keyboard & Mouse exclusively + Dynamic FPS view)
  $("swGameControls").addEventListener("click", () => {
    postToNative({ type: "set_game_controls", enabled: !state.gameControls });
  });
  $("swOnScreenControls").addEventListener("click", () => {
    postToNative({ type: "set_game_controls", onScreen: !state.onScreenControls });
  });
  $("sliderOpacity").addEventListener("input", (e) => {
    const val = parseInt(e.target.value, 10) || 65;
    e.target.style.setProperty("--op-pct", `${val}%`);
    postToNative({ type: "set_game_controls", opacity: val });
  });
  $("selectScheme").addEventListener("change", (e) => {
    state.scheme = e.target.value;
    postToNative({ type: "set_game_controls", scheme: e.target.value });
  });

  const commitQuickSens = (dx = 0, dy = 0) => {
    let sx = parseFloat($("inputQuickSensX").value);
    let sy = parseFloat($("inputQuickSensY").value);
    if (!Number.isFinite(sx)) sx = (state.bindings?.aim?.sensX ?? 1.30);
    if (!Number.isFinite(sy)) sy = (state.bindings?.aim?.sensY ?? 1.70);
    sx = Math.max(0.10, Math.min(10.00, +(sx + dx).toFixed(2)));
    sy = Math.max(0.10, Math.min(10.00, +(sy + dy).toFixed(2)));
    $("inputQuickSensX").value = sx.toFixed(2);
    $("inputQuickSensY").value = sy.toFixed(2);
    postToNative({ type: "set_game_controls", sensX: sx, sensY: sy });
  };
  $("btnQuickSensXUp").addEventListener("click", () => commitQuickSens(0.05, 0));
  $("btnQuickSensXDown").addEventListener("click", () => commitQuickSens(-0.05, 0));
  $("btnQuickSensYUp").addEventListener("click", () => commitQuickSens(0, 0.05));
  $("btnQuickSensYDown").addEventListener("click", () => commitQuickSens(0, -0.05));
  $("inputQuickSensX").addEventListener("focus", () => postToNative({ type: "focus_webview" }));
  $("inputQuickSensY").addEventListener("focus", () => postToNative({ type: "focus_webview" }));
  $("inputQuickSensX").addEventListener("change", () => commitQuickSens(0, 0));
  $("inputQuickSensY").addEventListener("change", () => commitQuickSens(0, 0));

  // ================= FULL-SCREEN CONTROLS EDITOR OVERLAY =================
  let editorDraft = null;
  let editorSelectedTapId = null;
  let activeScriptTapId = null;
  let listeningBindHandler = null;

  const cloneBindings = (src) => JSON.parse(JSON.stringify(src || state.bindings || {}));

  const getEditorVp = () => {
    const canvas = $("controlsEditorCanvas");
    const cRect = canvas.getBoundingClientRect();
    const cw = Math.max(1, cRect.width);
    const ch = Math.max(1, cRect.height);
    const vp = state.vpRect;
    if (vp && vp.w > 40 && vp.h > 40 && (vp.x - cRect.left + vp.w) <= cw + 4) {
      return {
        x: Math.max(0, vp.x - cRect.left),
        y: Math.max(0, vp.y - cRect.top),
        w: Math.min(cw, vp.w),
        h: Math.min(ch, vp.h),
        clientLeft: Math.max(cRect.left, vp.x),
        clientTop: Math.max(cRect.top, vp.y),
      };
    }
    return { x: 0, y: 0, w: cw, h: ch, clientLeft: cRect.left, clientTop: cRect.top };
  };

  const clientToNorm = (clientX, clientY) => {
    const evp = getEditorVp();
    return {
      x: Math.max(0.03, Math.min(0.97, +((clientX - evp.clientLeft) / evp.w).toFixed(4))),
      y: Math.max(0.03, Math.min(0.97, +((clientY - evp.clientTop) / evp.h).toFixed(4))),
    };
  };

  const stopKeyListening = () => {
    if (listeningBindHandler) {
      window.removeEventListener("keydown", listeningBindHandler.onKey, true);
      window.removeEventListener("mousedown", listeningBindHandler.onMouse, true);
      window.removeEventListener("contextmenu", listeningBindHandler.onCtx, true);
      listeningBindHandler = null;
    }
  };

  const captureKeyOrMouse = (promptMsg, onCaptured) => {
    stopKeyListening();
    showToast(promptMsg || "Press any key or mouse button (Esc to cancel)");
    const finish = (vk, label) => {
      stopKeyListening();
      if (vk) onCaptured(vk, label);
    };
    const onKey = (ke) => {
      ke.preventDefault();
      ke.stopPropagation();
      if (ke.key === "Escape") { stopKeyListening(); return; }
      let label = ke.key;
      if (label === " ") label = "Space";
      else if (label === "Control") label = "Ctrl";
      else if (label.startsWith("Arrow")) label = label.replace("Arrow", "");
      else if (label.length === 1) label = label.toUpperCase();
      finish(ke.keyCode || 32, label);
    };
    const onMouse = (me) => {
      if (me.button === 0) return;
      me.preventDefault();
      me.stopPropagation();
      const map = { 1: [4, "Middle click"], 2: [2, "Right click"], 3: [5, "X button1"], 4: [6, "X button2"] };
      const hit = map[me.button];
      if (hit) finish(hit[0], hit[1]);
    };
    const onCtx = (ce) => { ce.preventDefault(); ce.stopPropagation(); };
    listeningBindHandler = { onKey, onMouse, onCtx };
    window.addEventListener("keydown", onKey, true);
    window.addEventListener("mousedown", onMouse, true);
    window.addEventListener("contextmenu", onCtx, true);
  };

  const syncAimDrawerFields = () => {
    if (!editorDraft || !editorDraft.aim) return;
    const a = editorDraft.aim;
    $("aimStartStopKey").value = a.startStopLabel || "F1";
    $("aimSuspendKey").value = a.suspendLabel || "X";
    $("aimPropX").value = Number(a.x ?? 0.65).toFixed(2);
    $("aimPropY").value = Number(a.y ?? 0.50).toFixed(2);
    $("aimSensX").value = Number(a.sensX ?? 1.30).toFixed(2);
    $("aimSensY").value = Number(a.sensY ?? 1.70).toFixed(2);
    $("aimTweaks").value = String(a.tweaks ?? 16450);
    setSwitchState($("swAimAccel"), !!a.accel);
    setSwitchState($("swAimCrosshair"), !!a.crosshair);
    $("aimCrosshairStyle").value = a.crosshairStyle || "Cross";
    $("aimCrossSize").value = String(a.crosshairSize ?? 4);
    $("aimCrossOpacity").value = String(a.crosshairOpacity ?? 40);
    $("aimCrossColor").value = a.crosshairColor || "#ff9900";
    setSwitchState($("swAimFireClick"), a.fireEnabled !== false);
    $("aimFireX").value = Number(a.fireX ?? 0.74).toFixed(2);
    $("aimFireY").value = Number(a.fireY ?? 0.72).toFixed(2);
    setSwitchState($("swAimLookAround"), !!a.lookAroundEnabled);
    $("aimFreeLookX").value = Number(a.freeLookX ?? 0.78).toFixed(2);
    $("aimFreeLookY").value = Number(a.freeLookY ?? 0.25).toFixed(2);
    $("aimFreeLookKey").value = a.freeLookLabel || "Alt";
    setSwitchState($("swAimShowKeys"), a.showKeys !== false);
  };

  const makeDraggableNode = (el, onMove, onClickNoDrag) => {
    el.addEventListener("mousedown", (e) => {
      if (e.button !== 0 || e.target.closest("button")) return;
      e.stopPropagation();
      const startX = e.clientX;
      const startY = e.clientY;
      let moved = false;
      const onMouseMove = (me) => {
        if (Math.hypot(me.clientX - startX, me.clientY - startY) > 3) moved = true;
        if (!moved) return;
        const pos = clientToNorm(me.clientX, me.clientY);
        onMove(pos.x, pos.y);
        const evp = getEditorVp();
        el.style.left = `${Math.round(evp.x + pos.x * evp.w)}px`;
        el.style.top = `${Math.round(evp.y + pos.y * evp.h)}px`;
      };
      const onMouseUp = () => {
        window.removeEventListener("mousemove", onMouseMove);
        window.removeEventListener("mouseup", onMouseUp);
        if (moved) {
          syncAimDrawerFields();
        } else if (onClickNoDrag) {
          onClickNoDrag();
        }
      };
      window.addEventListener("mousemove", onMouseMove);
      window.addEventListener("mouseup", onMouseUp);
    });
  };

  const renderCeProfileList = () => {
    const listEl = $("ceProfileList");
    const profiles = (state.profiles && state.profiles.length > 0)
      ? state.profiles
      : [{ name: "Standard", builtIn: true }];
    const activeName = (editorDraft && editorDraft.name) || state.scheme || "Standard";
    $("ceActiveProfileName").textContent = activeName;

    listEl.innerHTML = "";
    profiles.forEach((p) => {
      const row = document.createElement("div");
      row.className = `ce-profile-row ${p.name === activeName ? "active" : ""}`;
      const nameSpan = document.createElement("span");
      nameSpan.textContent = p.name;
      row.appendChild(nameSpan);

      const acts = document.createElement("div");
      acts.className = "ce-profile-row-acts";

      if (!p.builtIn) {
        const ren = document.createElement("button");
        ren.className = "ce-profile-act";
        ren.title = "Rename";
        ren.innerHTML = "&#9998;";
        ren.addEventListener("click", (ev) => {
          ev.stopPropagation();
          const inp = document.createElement("input");
          inp.type = "text";
          inp.className = "ce-input";
          inp.style.width = "120px";
          inp.value = p.name;
          nameSpan.replaceWith(inp);
          inp.focus();
          inp.select();
          const done = () => {
            const next = inp.value.trim();
            if (next && next !== p.name) {
              postToNative({ type: "rename_profile", oldName: p.name, newName: next });
            } else {
              renderCeProfileList();
            }
          };
          inp.addEventListener("keydown", (ke) => { if (ke.key === "Enter") done(); });
          inp.addEventListener("blur", done);
        });
        acts.appendChild(ren);
      }

      const dup = document.createElement("button");
      dup.className = "ce-profile-act";
      dup.title = "Duplicate";
      dup.innerHTML = "&#10697;";
      dup.addEventListener("click", (ev) => {
        ev.stopPropagation();
        $("ceProfileMenu").classList.add("hidden");
        postToNative({ type: "duplicate_profile", srcName: p.name, newName: `${p.name} copy` });
      });
      acts.appendChild(dup);

      if (!p.builtIn) {
        const del = document.createElement("button");
        del.className = "ce-profile-act";
        del.title = "Delete";
        del.innerHTML = "&#128465;";
        del.addEventListener("click", (ev) => {
          ev.stopPropagation();
          $("ceProfileMenu").classList.add("hidden");
          postToNative({ type: "delete_profile", name: p.name });
        });
        acts.appendChild(del);
      }

      row.appendChild(acts);
      row.addEventListener("click", () => {
        $("ceProfileMenu").classList.add("hidden");
        postToNative({ type: "set_game_controls", scheme: p.name });
      });
      listEl.appendChild(row);
    });
  };

  function renderControlsEditor() {
    if (!state.controlsEditorOpen) return;
    if (!editorDraft) editorDraft = cloneBindings(state.bindings);
    $("controlsEditorOverlay").classList.toggle("no-sidebar", !state.sidebarOpen);
    renderCeProfileList();
    if ($("ceBoundPackages") && document.activeElement !== $("ceBoundPackages")) {
      $("ceBoundPackages").value = (editorDraft.boundPackages || []).join(", ");
    }

    const canvas = $("controlsEditorCanvas");
    canvas.innerHTML = "";
    const evp = getEditorVp();

    // Subtle viewport outline so keys clearly hug the phone screen
    const vpBox = document.createElement("div");
    vpBox.style.cssText = `position:absolute;left:${Math.round(evp.x)}px;top:${Math.round(evp.y)}px;width:${Math.round(evp.w)}px;height:${Math.round(evp.h)}px;border:1px dashed rgba(229,37,58,0.45);pointer-events:none;`;
    canvas.appendChild(vpBox);

    // 1. D-Pad node
    if (editorDraft.dpadEnabled) {
      const node = document.createElement("div");
      node.className = "ce-node";
      node.setAttribute("data-hit-region", "");
      node.style.left = `${Math.round(evp.x + (editorDraft.dpadX ?? 0.18) * evp.w)}px`;
      node.style.top = `${Math.round(evp.y + (editorDraft.dpadY ?? 0.74) * evp.h)}px`;
      node.innerHTML = `
        <div class="ce-dpad-ring">
          <div class="ce-dpad-cap ce-dpad-w">W</div>
          <div class="ce-dpad-cap ce-dpad-s">S</div>
          <div class="ce-dpad-cap ce-dpad-a">A</div>
          <div class="ce-dpad-cap ce-dpad-d">D</div>
        </div>
        <button class="ce-node-del" title="Delete">&times;</button>
      `;
      node.querySelector(".ce-node-del").addEventListener("click", (e) => {
        e.stopPropagation();
        editorDraft.dpadEnabled = false;
        renderControlsEditor();
      });
      makeDraggableNode(node, (nx, ny) => { editorDraft.dpadX = nx; editorDraft.dpadY = ny; });
      canvas.appendChild(node);
    }

    // 2. Aim, pan and shoot node (+ inline X / Y steppers + Gear drawer trigger)
    const aim = editorDraft.aim;
    if (aim && aim.enabled) {
      const node = document.createElement("div");
      node.className = "ce-node";
      node.setAttribute("data-hit-region", "");
      node.style.left = `${Math.round(evp.x + (aim.x ?? 0.65) * evp.w)}px`;
      node.style.top = `${Math.round(evp.y + (aim.y ?? 0.50) * evp.h)}px`;
      node.innerHTML = `
        <div class="ce-aim-wrap">
          <div class="ce-aim-stepper">
            <button type="button" data-ax="x" data-dir="1">&#9650;</button>
            <span>X ${Number(aim.sensX ?? 1.30).toFixed(2)}</span>
            <button type="button" data-ax="x" data-dir="-1">&#9660;</button>
          </div>
          <div class="ce-aim-core">
            <div class="ce-key-pill" data-bind-aim="1">${aim.startStopLabel || "F1"}</div>
            <button type="button" class="ce-aim-gear" title="Aim, pan and shoot settings">
              <svg viewBox="0 0 24 24" stroke="currentColor" stroke-width="2" fill="none"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06A1.65 1.65 0 0 0 4.68 15a1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06A1.65 1.65 0 0 0 9 4.68a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06A1.65 1.65 0 0 0 19.4 9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"/></svg>
            </button>
          </div>
          <div class="ce-aim-stepper">
            <button type="button" data-ax="y" data-dir="1">&#9650;</button>
            <span>${Number(aim.sensY ?? 1.70).toFixed(2)} Y</span>
            <button type="button" data-ax="y" data-dir="-1">&#9660;</button>
          </div>
        </div>
      `;
      node.querySelectorAll("[data-ax]").forEach((btn) => {
        btn.addEventListener("click", (e) => {
          e.stopPropagation();
          const dir = parseInt(btn.dataset.dir, 10);
          if (btn.dataset.ax === "x") aim.sensX = Math.max(0.10, Math.min(10.0, +(aim.sensX + dir * 0.05).toFixed(2)));
          else aim.sensY = Math.max(0.10, Math.min(10.0, +(aim.sensY + dir * 0.05).toFixed(2)));
          syncAimDrawerFields();
          renderControlsEditor();
        });
      });
      node.querySelector(".ce-aim-gear").addEventListener("click", (e) => {
        e.stopPropagation();
        $("scriptSettingsDrawer").classList.add("hidden");
        $("aimSettingsDrawer").classList.remove("hidden");
        syncAimDrawerFields();
      });
      makeDraggableNode(
        node,
        (nx, ny) => { aim.x = nx; aim.y = ny; },
        () => captureKeyOrMouse("Press key/mouse for Start/Stop Aim", (vk, lbl) => {
          aim.startStopVk = vk;
          aim.startStopLabel = lbl;
          syncAimDrawerFields();
          renderControlsEditor();
        })
      );
      canvas.appendChild(node);

      // Draggable & Resizable Aim Zone box (defaults to exact right half: x=0.50, y=0.00, w=0.50, h=1.00)
      let azX = Math.max(0, Math.min(0.92, editorDraft.aimZoneX ?? 0.50));
      let azY = Math.max(0, Math.min(0.92, editorDraft.aimZoneY ?? 0.00));
      let azW = Math.max(0.08, Math.min(1.0 - azX, editorDraft.aimZoneW ?? 0.50));
      let azH = Math.max(0.08, Math.min(1.0 - azY, editorDraft.aimZoneH ?? 1.00));
      const aimBox = document.createElement("div");
      aimBox.className = "ce-aim-zone-box";
      const syncBoxDom = () => {
        aimBox.style.left = `${Math.round(evp.x + azX * evp.w)}px`;
        aimBox.style.top = `${Math.round(evp.y + azY * evp.h)}px`;
        aimBox.style.width = `${Math.max(20, Math.round(azW * evp.w))}px`;
        aimBox.style.height = `${Math.max(20, Math.round(azH * evp.h))}px`;
      };
      syncBoxDom();
      aimBox.innerHTML = `
        <span class="ce-aim-zone-lbl" data-hit-region>Aim Zone</span>
        <div class="ce-az-handle ce-az-nw" data-h="nw" data-hit-region></div>
        <div class="ce-az-handle ce-az-n" data-h="n" data-hit-region></div>
        <div class="ce-az-handle ce-az-ne" data-h="ne" data-hit-region></div>
        <div class="ce-az-handle ce-az-e" data-h="e" data-hit-region></div>
        <div class="ce-az-handle ce-az-se" data-h="se" data-hit-region></div>
        <div class="ce-az-handle ce-az-s" data-h="s" data-hit-region></div>
        <div class="ce-az-handle ce-az-sw" data-h="sw" data-hit-region></div>
        <div class="ce-az-handle ce-az-w" data-h="w" data-hit-region></div>
      `;
      aimBox.addEventListener("mousedown", (e) => {
        if (e.button !== 0) return;
        e.stopPropagation();
        const handle = e.target.getAttribute("data-h");
        const startX = e.clientX;
        const startY = e.clientY;
        const origX = azX, origY = azY, origW = azW, origH = azH;
        const onMove = (me) => {
          const dx = (me.clientX - startX) / Math.max(1, evp.w);
          const dy = (me.clientY - startY) / Math.max(1, evp.h);
          if (!handle) {
            azX = Math.max(0, Math.min(1.0 - origW, +(origX + dx).toFixed(4)));
            azY = Math.max(0, Math.min(1.0 - origH, +(origY + dy).toFixed(4)));
          } else {
            let nx = origX, ny = origY, nw = origW, nh = origH;
            if (handle.includes("w")) {
              const rx = Math.max(0, Math.min(origX + origW - 0.08, origX + dx));
              nw = origW + (origX - rx);
              nx = rx;
            }
            if (handle.includes("e")) {
              nw = Math.max(0.08, Math.min(1.0 - nx, origW + dx));
            }
            if (handle.includes("n")) {
              const ry = Math.max(0, Math.min(origY + origH - 0.08, origY + dy));
              nh = origH + (origY - ry);
              ny = ry;
            }
            if (handle.includes("s")) {
              nh = Math.max(0.08, Math.min(1.0 - ny, origH + dy));
            }
            azX = +nx.toFixed(4);
            azY = +ny.toFixed(4);
            azW = +nw.toFixed(4);
            azH = +nh.toFixed(4);
          }
          editorDraft.aimZoneX = azX;
          editorDraft.aimZoneY = azY;
          editorDraft.aimZoneW = azW;
          editorDraft.aimZoneH = azH;
          syncBoxDom();
        };
        const onUp = () => {
          window.removeEventListener("mousemove", onMove);
          window.removeEventListener("mouseup", onUp);
          syncHitRegions();
        };
        window.addEventListener("mousemove", onMove);
        window.addEventListener("mouseup", onUp);
      });
      canvas.appendChild(aimBox);

      // Fire with left click draggable mouse icon
      if (aim.fireEnabled !== false) {
        const fNode = document.createElement("div");
        fNode.className = "ce-node ce-fire-node";
        fNode.setAttribute("data-hit-region", "");
        fNode.style.left = `${Math.round(evp.x + (aim.fireX ?? 0.74) * evp.w)}px`;
        fNode.style.top = `${Math.round(evp.y + (aim.fireY ?? 0.72) * evp.h)}px`;
        fNode.innerHTML = `
          <svg viewBox="0 0 28 36">
            <rect x="3" y="2" width="22" height="32" rx="11" fill="#18191C" stroke="#E8EAEF" stroke-width="1.8"/>
            <path d="M14 2v12H3V13A11 11 0 0 1 14 2z" fill="#E5253A"/>
            <line x1="14" y1="2" x2="14" y2="15" stroke="#E8EAEF" stroke-width="1.5"/>
            <line x1="3" y1="15" x2="25" y2="15" stroke="#E8EAEF" stroke-width="1.5"/>
          </svg>
          <button class="ce-node-del" title="Disable Fire with left click">&times;</button>
        `;
        fNode.querySelector(".ce-node-del").addEventListener("click", (e) => {
          e.stopPropagation();
          aim.fireEnabled = false;
          syncAimDrawerFields();
          renderControlsEditor();
        });
        makeDraggableNode(fNode, (nx, ny) => { aim.fireX = nx; aim.fireY = ny; });
        canvas.appendChild(fNode);
      }

      // Free look draggable eye node
      if (aim.lookAroundEnabled) {
        const flNode = document.createElement("div");
        flNode.className = "ce-node";
        flNode.setAttribute("data-hit-region", "");
        flNode.style.left = `${Math.round(evp.x + (aim.freeLookX ?? 0.78) * evp.w)}px`;
        flNode.style.top = `${Math.round(evp.y + (aim.freeLookY ?? 0.25) * evp.h)}px`;
        flNode.innerHTML = `
          <div style="display:flex;flex-direction:column;align-items:center;gap:3px;">
            <svg width="28" height="18" viewBox="0 0 36 22"><path d="M2 11s6-8 16-8 16 8 16 8-6 8-16 8-16-8-16-8z" stroke="#FFFFFF" stroke-width="2" fill="rgba(24,25,28,0.8)"/><circle cx="18" cy="11" r="4" fill="#E5253A"/></svg>
            <div class="ce-key-pill">${aim.freeLookLabel || "Alt"}</div>
          </div>
          <button class="ce-node-del" title="Remove Free look">&times;</button>
        `;
        flNode.querySelector(".ce-node-del").addEventListener("click", (e) => {
          e.stopPropagation();
          aim.lookAroundEnabled = false;
          syncAimDrawerFields();
          renderControlsEditor();
        });
        makeDraggableNode(
          flNode,
          (nx, ny) => { aim.freeLookX = nx; aim.freeLookY = ny; },
          () => captureKeyOrMouse("Press key/mouse for Free look", (vk, lbl) => {
            aim.freeLookVk = vk;
            aim.freeLookLabel = lbl;
            syncAimDrawerFields();
            renderControlsEditor();
          })
        );
        canvas.appendChild(flNode);
      }
    }

    // 3. Tap spot / Repeated tap / Script nodes
    (editorDraft.taps || []).forEach((t) => {
      const node = document.createElement("div");
      node.className = `ce-node ${editorSelectedTapId === t.id ? "selected" : ""}`;
      node.setAttribute("data-hit-region", "");
      node.style.left = `${Math.round(evp.x + (t.x ?? 0.5) * evp.w)}px`;
      node.style.top = `${Math.round(evp.y + (t.y ?? 0.5) * evp.h)}px`;

      const pillHtml = t.kind === "script"
        ? `<div class="ce-script-pill"><span class="ce-script-icon"><svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.6"><path d="M5.5 4.5L2 8l3.5 3.5M10.5 4.5L14 8l-3.5 3.5M9 3.5L7 12.5"/></svg></span><span>${t.label || "?"}</span></div>`
        : `<div class="ce-key-pill">${t.label || "?"}</div>`;
      if (t.kind === "repeat") {
        node.innerHTML = `<div class="ce-node-repeat-ring">${pillHtml}</div><button class="ce-node-del">&times;</button>`;
      } else if (t.kind === "script") {
        node.innerHTML = `<div style="position:relative;">${pillHtml}<button type="button" class="ce-script-badge" title="Script settings"><svg viewBox="0 0 24 24" stroke="currentColor" stroke-width="2" fill="none"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06A1.65 1.65 0 0 0 4.68 15a1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06A1.65 1.65 0 0 0 9 4.68a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06A1.65 1.65 0 0 0 19.4 9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"/></svg></button></div><button class="ce-node-del">&times;</button>`;
      } else {
        node.innerHTML = `${pillHtml}<button class="ce-node-del">&times;</button>`;
      }

      node.querySelector(".ce-node-del").addEventListener("click", (e) => {
        e.stopPropagation();
        editorDraft.taps = (editorDraft.taps || []).filter((x) => x.id !== t.id);
        if (activeScriptTapId === t.id) {
          activeScriptTapId = null;
          $("scriptSettingsDrawer").classList.add("hidden");
        }
        renderControlsEditor();
      });

      const sBadge = node.querySelector(".ce-script-badge");
      if (sBadge) {
        sBadge.addEventListener("click", (e) => {
          e.stopPropagation();
          openScriptSettingsDrawer(t);
        });
      }

      makeDraggableNode(
        node,
        (nx, ny) => {
          t.x = nx;
          t.y = ny;
          if (activeScriptTapId === t.id && !$("scriptSettingsDrawer").classList.contains("hidden")) {
            $("scriptPropX").value = Number(nx).toFixed(2);
            $("scriptPropY").value = Number(ny).toFixed(2);
          }
        },
        () => {
          editorSelectedTapId = t.id;
          renderControlsEditor();
          captureKeyOrMouse(`Press key or mouse button to bind ${t.kind}`, (vk, lbl) => {
            t.vk = vk;
            t.label = lbl;
            if (activeScriptTapId === t.id) $("scriptBindKey").value = lbl;
            renderControlsEditor();
          });
        }
      );
      canvas.appendChild(node);
    });
    syncHitRegions();
  }

  const openScriptSettingsDrawer = (t) => {
    if (!t) return;
    activeScriptTapId = t.id;
    $("aimSettingsDrawer").classList.add("hidden");
    $("scriptSettingsDrawer").classList.remove("hidden");
    $("scriptBindKey").value = t.label || "?";
    $("scriptPropX").value = Number(t.x ?? 0.5).toFixed(2);
    $("scriptPropY").value = Number(t.y ?? 0.5).toFixed(2);
    $("scriptEditorText").value = t.scriptText || "";
    setSwitchState($("swScriptShowKeys"), t.showKeys !== false);
  };

  const addWidgetAtNorm = (kind, nx, ny) => {
    if (!editorDraft) editorDraft = cloneBindings(state.bindings);
    if (!editorDraft.taps) editorDraft.taps = [];
    const uid = () => `n_${Date.now().toString(36)}_${Math.random().toString(36).slice(2, 6)}`;

    if (kind === "dpad") {
      editorDraft.dpadEnabled = true;
      editorDraft.dpadX = nx;
      editorDraft.dpadY = ny;
      renderControlsEditor();
    } else if (kind === "aim") {
      editorDraft.aim = editorDraft.aim || {};
      editorDraft.aim.enabled = true;
      editorDraft.aim.x = nx;
      editorDraft.aim.y = ny;
      if (editorDraft.aim.fireEnabled === undefined) editorDraft.aim.fireEnabled = true;
      renderControlsEditor();
    } else if (kind === "freelook") {
      editorDraft.aim = editorDraft.aim || {};
      editorDraft.aim.enabled = true;
      editorDraft.aim.lookAroundEnabled = true;
      editorDraft.aim.freeLookX = nx;
      editorDraft.aim.freeLookY = ny;
      syncAimDrawerFields();
      renderControlsEditor();
    } else if (kind === "tap" || kind === "repeat" || kind === "script") {
      const id = uid();
      const item = {
        id,
        kind,
        vk: 0,
        label: "?",
        x: nx,
        y: ny,
        repeatCount: kind === "repeat" ? 5 : 1,
        scriptText: kind === "script" ? `tap ${(nx * 100).toFixed(2)} ${(ny * 100).toFixed(2)}\nwait 50` : "",
        showKeys: true,
      };
      editorDraft.taps.push(item);
      editorSelectedTapId = id;
      renderControlsEditor();
      if (kind === "script") {
        openScriptSettingsDrawer(item);
      }
      captureKeyOrMouse(`Press key or mouse button for ${kind}`, (vk, lbl) => {
        item.vk = vk;
        item.label = lbl;
        if (activeScriptTapId === id) $("scriptBindKey").value = lbl;
        renderControlsEditor();
      });
    }
  };

  // Custom pointer drag from palette -> compact circular node preview (no rectangular card box)
  document.querySelectorAll("#cePaletteGrid .ce-widget-tile").forEach((tile) => {
    tile.addEventListener("mousedown", (e) => {
      if (e.button !== 0) return;
      e.preventDefault();
      const kind = tile.getAttribute("data-widget");
      if (!kind) return;
      const startX = e.clientX;
      const startY = e.clientY;
      let dragging = false;
      let ghost = null;

      const onMove = (me) => {
        if (!dragging && Math.hypot(me.clientX - startX, me.clientY - startY) > 5) {
          dragging = true;
          ghost = document.createElement("div");
          ghost.className = "ce-drag-ghost";
          const svg = tile.querySelector("svg");
          if (svg) ghost.appendChild(svg.cloneNode(true));
          document.body.appendChild(ghost);
        }
        if (dragging && ghost) {
          ghost.style.left = `${me.clientX}px`;
          ghost.style.top = `${me.clientY}px`;
        }
      };

      const onUp = (ue) => {
        window.removeEventListener("mousemove", onMove);
        window.removeEventListener("mouseup", onUp);
        if (ghost) {
          ghost.remove();
          ghost = null;
        }
        if (!dragging) {
          addWidgetAtNorm(kind, 0.50, 0.50);
          return;
        }
        const cRect = $("controlsEditorCanvas").getBoundingClientRect();
        if (ue.clientX >= cRect.left && ue.clientX <= cRect.right && ue.clientY >= cRect.top && ue.clientY <= cRect.bottom) {
          const pos = clientToNorm(ue.clientX, ue.clientY);
          addWidgetAtNorm(kind, pos.x, pos.y);
        }
      };

      window.addEventListener("mousemove", onMove);
      window.addEventListener("mouseup", onUp);
    });
  });

  const openControlsEditorOverlay = () => {
    closeAllPopovers();
    ["modalSettingsBackdrop", "modalMacroBackdrop", "modalOthersBackdrop"].forEach((id) => {
      if ($(id)) $(id).classList.add("hidden");
    });
    state.wasHomeBeforeEditor = (state.viewMode !== "mirror");
    if (state.wasHomeBeforeEditor) {
      state.viewMode = "mirror";
      postToNative({ type: "set_view_mode", mode: "mirror" });
    }
    editorDraft = cloneBindings(state.bindings);
    state.controlsEditorOpen = true;
    $("aimSettingsDrawer").classList.add("hidden");
    $("scriptSettingsDrawer").classList.add("hidden");
    $("ceProfileMenu").classList.add("hidden");
    $("controlsEditorOverlay").classList.remove("hidden");
    postToNative({ type: "set_controls_editor_open", open: true });
    postToNative({ type: "focus_webview" });
    renderKeyBadges();
    updateViewportOverlays();
    renderControlsEditor();
    syncHitRegions();
  };

  const closeControlsEditorOverlay = () => {
    stopKeyListening();
    state.controlsEditorOpen = false;
    editorDraft = null;
    activeScriptTapId = null;
    $("controlsEditorOverlay").classList.add("hidden");
    $("aimSettingsDrawer").classList.add("hidden");
    $("scriptSettingsDrawer").classList.add("hidden");
    postToNative({ type: "set_controls_editor_open", open: false });
    if (state.wasHomeBeforeEditor) {
      state.wasHomeBeforeEditor = false;
      postToNative({ type: "set_view_mode", mode: "home" });
    }
    renderKeyBadges();
    updateViewportOverlays();
    syncHitRegions();
    postToNative({ type: "focus_viewport" });
  };

  $("btnControlsEditor").addEventListener("click", openControlsEditorOverlay);
  $("btnCloseControlsEditor").addEventListener("click", closeControlsEditorOverlay);

  $("btnCeProfileDropdown").addEventListener("click", (e) => {
    e.stopPropagation();
    $("ceProfileMenu").classList.toggle("hidden");
    renderCeProfileList();
  });
  $("btnCeCreateProfile").addEventListener("click", (e) => {
    e.stopPropagation();
    $("ceProfileMenu").classList.add("hidden");
    const count = (state.profiles || []).length + 1;
    postToNative({ type: "create_profile", name: `Custom ${count}`, category: state.activeCategory || "general" });
  });
  $("btnCeImportScheme").addEventListener("click", () => $("hiddenSchemeFileInput").click());
  $("hiddenSchemeFileInput").addEventListener("change", (e) => {
    const file = e.target.files && e.target.files[0];
    if (!file) return;
    const reader = new FileReader();
    reader.onload = () => {
      try {
        const parsed = JSON.parse(String(reader.result));
        postToNative({ type: "import_profile", profile: parsed });
      } catch {
        showToast("Invalid control scheme JSON");
      }
    };
    reader.readAsText(file);
    e.target.value = "";
  });
  $("btnCeExportScheme").addEventListener("click", () => {
    const data = editorDraft || state.bindings;
    const blob = new Blob([JSON.stringify(data, null, 2)], { type: "application/json" });
    const a = document.createElement("a");
    a.href = URL.createObjectURL(blob);
    a.download = `${(data.name || "scheme").replace(/\s+/g, "_")}.json`;
    a.click();
    showToast("Control scheme exported");
  });

  $("btnCeReset").addEventListener("click", () => {
    editorDraft = null;
    postToNative({ type: "reset_active_profile" });
  });
  $("btnCeSave").addEventListener("click", () => {
    if (!editorDraft) return;
    const nextCat = (editorDraft.aim && editorDraft.aim.enabled) ? "fps" : (editorDraft.category || state.activeCategory || "general");
    editorDraft.category = nextCat;
    state.bindings = cloneBindings(editorDraft);
    postToNative({
      type: "set_game_controls",
      category: nextCat,
      sensX: editorDraft.aim ? editorDraft.aim.sensX : 1.30,
      sensY: editorDraft.aim ? editorDraft.aim.sensY : 1.70,
      bindings: editorDraft,
    });
    showToast("Control scheme saved");
    closeControlsEditorOverlay();
  });

  // Aim & Script settings drawer bindings
  $("btnCloseAimDrawer").addEventListener("click", () => $("aimSettingsDrawer").classList.add("hidden"));
  $("btnCloseScriptDrawer").addEventListener("click", () => $("scriptSettingsDrawer").classList.add("hidden"));
  $("scriptBindKey").addEventListener("click", (e) => {
    e.stopPropagation();
    const t = editorDraft && (editorDraft.taps || []).find((x) => x.id === activeScriptTapId);
    if (!t) return;
    captureKeyOrMouse("Press key or mouse button for Script", (vk, lbl) => {
      t.vk = vk;
      t.label = lbl;
      $("scriptBindKey").value = lbl;
      renderControlsEditor();
    });
  });
  $("scriptPropX").addEventListener("input", (e) => {
    const t = editorDraft && (editorDraft.taps || []).find((x) => x.id === activeScriptTapId);
    if (t) { t.x = Math.max(0.03, Math.min(0.97, parseFloat(e.target.value) || 0.50)); renderControlsEditor(); }
  });
  $("scriptPropY").addEventListener("input", (e) => {
    const t = editorDraft && (editorDraft.taps || []).find((x) => x.id === activeScriptTapId);
    if (t) { t.y = Math.max(0.03, Math.min(0.97, parseFloat(e.target.value) || 0.50)); renderControlsEditor(); }
  });
  $("scriptEditorText").addEventListener("input", (e) => {
    const t = editorDraft && (editorDraft.taps || []).find((x) => x.id === activeScriptTapId);
    if (t) t.scriptText = e.target.value;
  });
  $("swScriptShowKeys").addEventListener("click", () => {
    const t = editorDraft && (editorDraft.taps || []).find((x) => x.id === activeScriptTapId);
    const next = !$("swScriptShowKeys").classList.contains("active");
    setSwitchState($("swScriptShowKeys"), next);
    if (t) t.showKeys = next;
  });
  $("btnDeleteScriptNode").addEventListener("click", () => {
    if (editorDraft && activeScriptTapId) {
      editorDraft.taps = (editorDraft.taps || []).filter((x) => x.id !== activeScriptTapId);
    }
    activeScriptTapId = null;
    $("scriptSettingsDrawer").classList.add("hidden");
    renderControlsEditor();
  });

  const bindAimKeyInput = (el, onKeySet) => {
    el.addEventListener("click", (e) => {
      e.stopPropagation();
      captureKeyOrMouse("Press key or mouse button...", (vk, lbl) => {
        el.value = lbl;
        onKeySet(vk, lbl);
        renderControlsEditor();
      });
    });
  };
  bindAimKeyInput($("aimStartStopKey"), (vk, lbl) => { if (editorDraft?.aim) { editorDraft.aim.startStopVk = vk; editorDraft.aim.startStopLabel = lbl; } });
  bindAimKeyInput($("aimSuspendKey"), (vk, lbl) => { if (editorDraft?.aim) { editorDraft.aim.suspendVk = vk; editorDraft.aim.suspendLabel = lbl; } });
  bindAimKeyInput($("aimFreeLookKey"), (vk, lbl) => { if (editorDraft?.aim) { editorDraft.aim.freeLookVk = vk; editorDraft.aim.freeLookLabel = lbl; } });

  [
    ["aimPropX", (v) => { if (editorDraft?.aim) editorDraft.aim.x = Math.max(0.03, Math.min(0.97, parseFloat(v) || 0.65)); }],
    ["aimPropY", (v) => { if (editorDraft?.aim) editorDraft.aim.y = Math.max(0.03, Math.min(0.97, parseFloat(v) || 0.50)); }],
    ["aimSensX", (v) => { if (editorDraft?.aim) editorDraft.aim.sensX = Math.max(0.10, Math.min(10.0, parseFloat(v) || 1.30)); }],
    ["aimSensY", (v) => { if (editorDraft?.aim) editorDraft.aim.sensY = Math.max(0.10, Math.min(10.0, parseFloat(v) || 1.70)); }],
    ["aimTweaks", (v) => { if (editorDraft?.aim) editorDraft.aim.tweaks = parseInt(v, 10) || 16450; }],
    ["aimCrossSize", (v) => { if (editorDraft?.aim) editorDraft.aim.crosshairSize = Math.max(1, Math.min(20, parseInt(v, 10) || 4)); }],
    ["aimCrossOpacity", (v) => { if (editorDraft?.aim) editorDraft.aim.crosshairOpacity = Math.max(5, Math.min(100, parseInt(v, 10) || 40)); }],
    ["aimCrossColor", (v) => { if (editorDraft?.aim) editorDraft.aim.crosshairColor = v.trim() || "#ff9900"; }],
    ["aimFireX", (v) => { if (editorDraft?.aim) editorDraft.aim.fireX = Math.max(0.03, Math.min(0.97, parseFloat(v) || 0.74)); }],
    ["aimFireY", (v) => { if (editorDraft?.aim) editorDraft.aim.fireY = Math.max(0.03, Math.min(0.97, parseFloat(v) || 0.72)); }],
    ["aimFreeLookX", (v) => { if (editorDraft?.aim) editorDraft.aim.freeLookX = Math.max(0.03, Math.min(0.97, parseFloat(v) || 0.78)); }],
    ["aimFreeLookY", (v) => { if (editorDraft?.aim) editorDraft.aim.freeLookY = Math.max(0.03, Math.min(0.97, parseFloat(v) || 0.25)); }],
  ].forEach(([id, fn]) => {
    $(id).addEventListener("input", (e) => { fn(e.target.value); renderControlsEditor(); });
  });
  $("aimCrosshairStyle").addEventListener("change", (e) => {
    if (editorDraft?.aim) editorDraft.aim.crosshairStyle = e.target.value;
  });

  [
    ["swAimAccel", (b) => { if (editorDraft?.aim) editorDraft.aim.accel = b; }],
    ["swAimCrosshair", (b) => { if (editorDraft?.aim) editorDraft.aim.crosshair = b; }],
    ["swAimFireClick", (b) => { if (editorDraft?.aim) editorDraft.aim.fireEnabled = b; }],
    ["swAimLookAround", (b) => { if (editorDraft?.aim) editorDraft.aim.lookAroundEnabled = b; }],
    ["swAimShowKeys", (b) => { if (editorDraft?.aim) editorDraft.aim.showKeys = b; }],
  ].forEach(([id, fn]) => {
    $(id).addEventListener("click", () => {
      const next = !$(id).classList.contains("active");
      setSwitchState($(id), next);
      fn(next);
      renderControlsEditor();
    });
  });
  $("btnDeleteAimNode").addEventListener("click", () => {
    if (editorDraft?.aim) editorDraft.aim.enabled = false;
    $("aimSettingsDrawer").classList.add("hidden");
    renderControlsEditor();
  });

  // Screen Recording Popover
  $("btnStartRecording").addEventListener("click", () => {
    postToNative({ type: "toggle_recording" });
    closeAllPopovers();
  });
  $("btnMyVideos").addEventListener("click", () => {
    postToNative({ type: "open_videos" });
    closeAllPopovers();
  });

  // Rotate Popover
  document.querySelectorAll("[data-rotate]").forEach((btn) => {
    btn.addEventListener("click", () => {
      postToNative({ type: "rotate", mode: btn.getAttribute("data-rotate") });
      closeAllPopovers();
    });
  });

  // Eco Mode Popover
  $("swEcoMode").addEventListener("click", () => {
    postToNative({ type: "set_eco_mode", enabled: !state.ecoMode });
  });
  $("swEcoSound").addEventListener("click", () => {
    if (!state.ecoMode) return;
    postToNative({ type: "set_eco_mode", sound: !state.ecoSound });
  });
  const commitEcoFps = (val) => {
    const clamped = Math.max(1, Math.min(30, parseInt(val, 10) || 5));
    $("inputEcoFps").value = String(clamped);
    postToNative({ type: "set_eco_mode", fps: clamped });
  };
  $("btnEcoUp").addEventListener("click", () => commitEcoFps(state.ecoFps + 1));
  $("btnEcoDown").addEventListener("click", () => commitEcoFps(state.ecoFps - 1));
  $("inputEcoFps").addEventListener("focus", () => postToNative({ type: "focus_webview" }));
  $("inputEcoFps").addEventListener("change", (e) => commitEcoFps(e.target.value));

  // Macro Manager Modal + Floating Recording HUD
  $("btnMacroClose").addEventListener("click", () => {
    $("modalMacroBackdrop").classList.add("hidden");
    syncHitRegions();
  });
  [$("btnRecordNewMacro"), $("btnEmptyRecord"), $("btnStopMacroHud")].forEach((b) =>
    b.addEventListener("click", () => {
      const starting = !state.recordingMacro;
      postToNative({ type: "macro_record_toggle" });
      if (starting) {
        $("modalMacroBackdrop").classList.add("hidden");
        syncHitRegions();
      }
    })
  );
  $("btnEmptyImport").addEventListener("click", () => $("hiddenMacroFileInput").click());
  $("hiddenMacroFileInput").addEventListener("change", (e) => {
    const file = e.target.files && e.target.files[0];
    if (!file) return;
    const reader = new FileReader();
    reader.onload = () => {
      try {
        const parsed = JSON.parse(String(reader.result));
        postToNative({ type: "macro_import", macro: parsed });
      } catch {
        showToast("Invalid macro JSON file");
      }
    };
    reader.readAsText(file);
  });
  $("inputMacroSearch").addEventListener("input", renderMacros);
  document.querySelectorAll(".macro-tab").forEach((tab, idx) => {
    tab.addEventListener("click", () => {
      document.querySelectorAll(".macro-tab").forEach((t) => t.classList.remove("active"));
      tab.classList.add("active");
      state.macroTab = idx === 1 ? "recent" : (idx === 2 ? "logs" : "all");
      renderMacros();
    });
  });

  // ================= SETTINGS MODAL (11 MSI APP PLAYER TABS) =================
  const bindSwitchToggle = (el) => {
    if (!el) return;
    el.addEventListener("click", () => {
      const next = !el.classList.contains("active");
      setSwitchState(el, next);
      updateCliPreview();
    });
  };

  [
    "swSetShowFps", "swSetPerfMode", "swSetFastAnim", "swSetMonitorBattery",
    "swSetEnableVideo", "swSetFullscreenAll", "swSetEnableAudio",
    "swSetEnableKb", "swSetEnableMouse", "swSetLockCursor", "swSetFwdClicks",
    "swSetTurnOffScreen", "swSetDiscord",
    "swSetEscFs", "swSetEscUnlock",
    "swSetConnectLocal", "swSetShowTouches", "swSetPointerLoc"
  ].forEach((id) => bindSwitchToggle($(id)));

  const updateRedSliderTrack = (slider) => {
    if (!slider) return;
    const min = parseFloat(slider.min);
    const max = parseFloat(slider.max);
    const val = parseFloat(slider.value);
    const pct = max > min ? ((val - min) / (max - min)) * 100 : 0;
    slider.style.setProperty("--pct", `${pct}%`);
  };

  const updateFpsSliderLabel = () => {
    const v = parseInt($("setFpsSlider").value, 10) || 0;
    $("lblFpsLimitVal").textContent = v < 30 ? "Automatic" : `${v} FPS`;
    updateRedSliderTrack($("setFpsSlider"));
    updateCliPreview();
  };
  $("setFpsSlider").addEventListener("input", updateFpsSliderLabel);

  const updatePointerSpeedLabel = () => {
    const v = parseInt($("setPointerSpeedSlider").value, 10);
    $("lblPointerSpeedVal").textContent = v <= -8 ? "Leave unchanged" : (v > 0 ? `+${v}` : String(v));
    updateRedSliderTrack($("setPointerSpeedSlider"));
    updateCliPreview();
  };
  $("setPointerSpeedSlider").addEventListener("input", updatePointerSpeedLabel);

  const updateCustomDpiVisibility = () => {
    const dpiChecked = document.querySelector('input[name="dpiRadio"]:checked');
    const isCustom = !!(dpiChecked && dpiChecked.value === "custom");
    $("setCustomDpiWrap").classList.toggle("hidden", !isCustom);
  };
  document.querySelectorAll('input[name="dpiRadio"]').forEach((r) => {
    r.addEventListener("change", updateCustomDpiVisibility);
  });
  document.querySelectorAll('input[name="cursorStyle"]').forEach((r) => {
    r.addEventListener("change", () => {
      document.body.classList.toggle("msi-cursor", r.value !== "system");
    });
  });

  const renderDetectedEncodersList = () => {
    const wrap = $("setDetectedEncodersList");
    if (!wrap) return;
    wrap.innerHTML = "";
    const encoders = (state.detectedEncoders || []).filter((n) => !/decoder/i.test(n));
    wrap.classList.toggle("hidden", encoders.length === 0);
    if (encoders.length === 0) return;

    const cur = ($("setVideoEncoder").value || "").trim();
    const grp = document.createElement("div");
    grp.className = "codec-group";
    const head = document.createElement("div");
    head.className = "codec-group-title";
    head.textContent = `Device Video Encoders (${encoders.length})`;
    grp.appendChild(head);
    const chips = document.createElement("div");
    chips.className = "codec-group-chips";
    encoders.forEach((name) => {
      const chip = document.createElement("button");
      chip.type = "button";
      chip.className = `encoder-chip ${cur === name ? "selected" : ""}`;
      chip.textContent = name;
      chip.addEventListener("click", () => {
        $("setVideoEncoder").value = name;
        renderDetectedEncodersList();
        updateCliPreview();
      });
      chips.appendChild(chip);
    });
    grp.appendChild(chips);
    wrap.appendChild(grp);
  };

  const updateBatteryHint = () => {
    const el = $("setBatteryHint");
    if (!el) return;
    if (state.batteryLevel >= 0) {
      el.textContent = `Battery: ${state.batteryLevel}% | Temp: ${Number(state.batteryTempC || 0).toFixed(1)} \u00B0C (polls every 10s)`;
    } else {
      el.textContent = "Polls device every 10 seconds during session";
    }
  };

  const updateCliPreview = () => {
    const el = $("setCliPreview");
    if (!el) return;
    const parts = ["scrcpy.exe"];
    if (state.serial) parts.push(`-s ${state.serial}`);
    if (!$("swSetEnableVideo").classList.contains("active")) parts.push("--no-video");
    if (!$("swSetEnableAudio").classList.contains("active")) parts.push("--no-audio");
    const maxSz = parseInt($("setDispMaxSize").value, 10) || 0;
    if (maxSz > 0) parts.push(`--max-size=${maxSz}`);
    const fpsV = parseInt($("setFpsSlider").value, 10) || 0;
    if (fpsV >= 30) parts.push(`--max-fps=${fpsV}`);
    const br = ($("setVideoBitrate").value || "12M").trim();
    if (br) parts.push(`--video-bit-rate=${br}`);
    const vcodec = $("setVideoCodec").value || "h264";
    if (vcodec !== "h264") parts.push(`--video-codec=${vcodec}`);
    const acodec = $("setAudioCodec").value || "opus";
    if (acodec !== "opus") parts.push(`--audio-codec=${acodec}`);
    const bufMs = parseInt($("setVideoBuffer").value, 10) || 0;
    if (bufMs > 0) parts.push(`--video-buffer=${bufMs}`);
    const enc = ($("setVideoEncoder").value || "").trim();
    if (enc) parts.push(`--video-encoder=${enc}`);
    const protoEl = document.querySelector('input[name="inputProtocol"]:checked');
    if (protoEl && protoEl.value === "uhid") parts.push("-K -M");
    if ($("swSetTurnOffScreen").classList.contains("active")) parts.push("--turn-screen-off");
    if ($("swSetShowTouches").classList.contains("active")) parts.push("--show-touches");
    el.value = parts.join(" ");
  };

  const renderGameRulesList = () => {
    const listEl = $("setGamesRulesList");
    if (!listEl) return;
    listEl.innerHTML = "";
    const rules = (state.settings && state.settings.fullscreenGames) ? state.settings.fullscreenGames : {};
    const apps = (state.apps || []).filter((a) => a.isGame);
    if (apps.length === 0) {
      const empty = document.createElement("div");
      empty.className = "set-hint";
      empty.textContent = state.connected ? "No games detected or pinned on Home yet." : "Connect Android device to configure per-game rules.";
      listEl.appendChild(empty);
      return;
    }
    apps.forEach((app) => {
      const row = document.createElement("div");
      row.className = "set-row-between set-game-rule-row";
      const left = document.createElement("div");
      left.className = "set-game-rule-left";
      if (app.icon) {
        const img = document.createElement("img");
        img.src = `${app.icon}?v=${state.appsRevision}`;
        img.alt = "";
        left.appendChild(img);
      }
      const lbl = document.createElement("span");
      lbl.className = "set-sub-label";
      lbl.textContent = app.label;
      left.appendChild(lbl);

      const sw = document.createElement("button");
      sw.type = "button";
      sw.className = "msi-switch";
      sw.dataset.pkg = app.packageName;
      sw.innerHTML = '<span class="knob"></span>';
      setSwitchState(sw, !!rules[app.packageName]);
      sw.addEventListener("click", () => setSwitchState(sw, !sw.classList.contains("active")));

      row.appendChild(left);
      row.appendChild(sw);
      listEl.appendChild(row);
    });
  };

  const populateAudioDeviceSelects = () => {
    const spkSel = $("setSpeakerDev");
    const micSel = $("setMicDev");
    const curSpk = (state.settings && state.settings.speakerDevice) || "Windows default";
    const curMic = (state.settings && state.settings.micDevice) || "Windows default";
    spkSel.innerHTML = "";
    (state.speakersList || ["Windows default"]).forEach((n) => {
      const opt = document.createElement("option");
      opt.value = n;
      opt.textContent = n;
      spkSel.appendChild(opt);
    });
    spkSel.value = curSpk;

    micSel.innerHTML = "";
    (state.micsList || ["Windows default"]).forEach((n) => {
      const opt = document.createElement("option");
      opt.value = n;
      opt.textContent = n;
      micSel.appendChild(opt);
    });
    micSel.value = curMic;
  };

  const syncSettingsToUi = () => {
    const s = state.settings || {};
    // 1. Performance (0..240 aligned slider)
    const fpsLim = parseInt(s.fpsLimit, 10) || 0;
    $("setFpsSlider").value = fpsLim <= 0 ? 0 : Math.max(30, Math.min(240, fpsLim));
    updateFpsSliderLabel();
    setSwitchState($("swSetShowFps"), s.showFps !== false);
    setSwitchState($("swSetPerfMode"), !!s.performanceMode);
    setSwitchState($("swSetFastAnim"), !!s.fastAnimations);
    setSwitchState($("swSetMonitorBattery"), !!s.monitorBattery);
    updateBatteryHint();

    // 2. Display
    $("setDispMaxSize").value = String(s.maxSize ?? 1920);
    $("setDispOrient").value = s.screenOrientation || "auto";
    $("setCustomWidth").value = s.customWidth > 0 ? String(s.customWidth) : "";
    $("setCustomHeight").value = s.customHeight > 0 ? String(s.customHeight) : "";
    const dpi = parseInt(s.pixelDensity, 10) || 0;
    if (dpi === 160 || dpi === 240 || dpi === 320) {
      const r = document.querySelector(`input[name="dpiRadio"][value="${dpi}"]`);
      if (r) r.checked = true;
      $("setCustomDpi").value = "";
    } else if (dpi > 0) {
      const r = document.querySelector('input[name="dpiRadio"][value="custom"]');
      if (r) r.checked = true;
      $("setCustomDpi").value = String(dpi);
    } else {
      document.querySelectorAll('input[name="dpiRadio"]').forEach((r) => { r.checked = false; });
      $("setCustomDpi").value = "";
    }
    updateCustomDpiVisibility();
    const cStyle = document.querySelector(`input[name="cursorStyle"][value="${s.cursorStyle || "msi"}"]`);
    if (cStyle) cStyle.checked = true;

    // 3. Graphics & Stream
    setSwitchState($("swSetEnableVideo"), s.enableVideoStream !== false);
    $("setVideoBitrate").value = s.videoBitrate || "12M";
    $("setVideoCodec").value = s.videoCodec || "h264";
    $("setVideoBuffer").value = String(s.videoBufferMs || 0);
    $("setGraphicsRenderer").value = s.graphicsRenderer || "auto";
    $("setVideoEncoder").value = s.videoEncoder || "";
    renderDetectedEncodersList();

    // 4. Game settings (only games)
    setSwitchState($("swSetFullscreenAll"), !!s.fullscreenAllApps);
    renderGameRulesList();

    // 5. Devices
    setSwitchState($("swSetEnableAudio"), s.enableAudioStream !== false);
    $("setAudioCodec").value = s.audioCodec || "opus";
    populateAudioDeviceSelects();

    // 6. Controls & Input (protocol)
    const protoR = document.querySelector(`input[name="inputProtocol"][value="${s.inputProtocol || "uhid"}"]`);
    if (protoR) protoR.checked = true;
    setSwitchState($("swSetEnableKb"), s.enableKeyboardInput !== false);
    setSwitchState($("swSetEnableMouse"), s.enableMouseInput !== false);
    setSwitchState($("swSetLockCursor"), !!s.lockCursorInMirror);
    setSwitchState($("swSetFwdClicks"), !!s.forwardEveryMouseClick);
    const pSpeed = (s.pointerSpeed === undefined || s.pointerSpeed <= -8) ? -8 : s.pointerSpeed;
    $("setPointerSpeedSlider").value = String(pSpeed);
    updatePointerSpeedLabel();

    // 7. Preferences
    $("setLanguage").value = s.language || "English (United States)";
    setSwitchState($("swSetTurnOffScreen"), !!s.turnOffDeviceScreen);
    setSwitchState($("swSetDiscord"), !!s.discordConnect);
    setSwitchState($("swSetEscFs"), s.escExitFullscreen !== false);
    setSwitchState($("swSetEscUnlock"), s.escUnlockCursor !== false);
    $("setMediaFolder").value = s.mediaFolder || "";

    // 8. Shortcuts
    const sc = s.shortcuts || {};
    document.querySelectorAll(".msi-keybind").forEach((inp) => {
      const k = inp.getAttribute("data-sc");
      inp.value = sc[k] || "";
    });

    // 10. Advanced
    setSwitchState($("swSetConnectLocal"), !!s.connectLocal5555);
    setSwitchState($("swSetShowTouches"), !!s.showTouches);
    setSwitchState($("swSetPointerLoc"), !!s.pointerLocation);
    updateCliPreview();
  };

  const collectSettingsFromUi = () => {
    const fpsRaw = parseInt($("setFpsSlider").value, 10) || 0;
    const dpiChecked = document.querySelector('input[name="dpiRadio"]:checked');
    let pixelDensity = 0;
    if (dpiChecked) {
      if (dpiChecked.value === "custom") {
        pixelDensity = parseInt($("setCustomDpi").value, 10) || 0;
      } else {
        pixelDensity = parseInt(dpiChecked.value, 10) || 0;
      }
    }
    const cursorChecked = document.querySelector('input[name="cursorStyle"]:checked');
    const protoChecked = document.querySelector('input[name="inputProtocol"]:checked');
    const pSpeedRaw = parseInt($("setPointerSpeedSlider").value, 10);

    const fullscreenGames = {};
    document.querySelectorAll("#setGamesRulesList .msi-switch").forEach((sw) => {
      if (sw.classList.contains("active")) fullscreenGames[sw.dataset.pkg] = true;
    });

    const shortcuts = {};
    document.querySelectorAll(".msi-keybind").forEach((inp) => {
      shortcuts[inp.getAttribute("data-sc")] = inp.value.trim();
    });

    return {
      fpsLimit: fpsRaw < 30 ? 0 : fpsRaw,
      showFps: $("swSetShowFps").classList.contains("active"),
      performanceMode: $("swSetPerfMode").classList.contains("active"),
      fastAnimations: $("swSetFastAnim").classList.contains("active"),
      monitorBattery: $("swSetMonitorBattery").classList.contains("active"),
      maxSize: parseInt($("setDispMaxSize").value, 10) || 0,
      screenOrientation: $("setDispOrient").value,
      customWidth: parseInt($("setCustomWidth").value, 10) || 0,
      customHeight: parseInt($("setCustomHeight").value, 10) || 0,
      pixelDensity,
      cursorStyle: cursorChecked ? cursorChecked.value : "msi",
      enableVideoStream: $("swSetEnableVideo").classList.contains("active"),
      videoBitrate: ($("setVideoBitrate").value || "12M").trim(),
      videoCodec: $("setVideoCodec").value,
      videoBufferMs: parseInt($("setVideoBuffer").value, 10) || 0,
      graphicsRenderer: $("setGraphicsRenderer").value,
      videoEncoder: ($("setVideoEncoder").value || "").trim(),
      fullscreenAllApps: $("swSetFullscreenAll").classList.contains("active"),
      fullscreenGames,
      enableAudioStream: $("swSetEnableAudio").classList.contains("active"),
      audioCodec: $("setAudioCodec").value,
      speakerDevice: $("setSpeakerDev").value || "Windows default",
      micDevice: $("setMicDev").value || "Windows default",
      inputProtocol: protoChecked ? protoChecked.value : "uhid",
      enableKeyboardInput: $("swSetEnableKb").classList.contains("active"),
      enableMouseInput: $("swSetEnableMouse").classList.contains("active"),
      lockCursorInMirror: $("swSetLockCursor").classList.contains("active"),
      forwardEveryMouseClick: $("swSetFwdClicks").classList.contains("active"),
      pointerSpeed: pSpeedRaw <= -8 ? -99 : pSpeedRaw,
      language: $("setLanguage").value,
      turnOffDeviceScreen: $("swSetTurnOffScreen").classList.contains("active"),
      discordConnect: $("swSetDiscord").classList.contains("active"),
      escExitFullscreen: $("swSetEscFs").classList.contains("active"),
      escUnlockCursor: $("swSetEscUnlock").classList.contains("active"),
      mediaFolder: $("setMediaFolder").value.trim(),
      shortcuts,
      connectLocal5555: $("swSetConnectLocal").classList.contains("active"),
      showTouches: $("swSetShowTouches").classList.contains("active"),
      pointerLocation: $("swSetPointerLoc").classList.contains("active"),
    };
  };

  const openSettingsModal = () => {
    postToNative({ type: "refresh_audio_devices" });
    syncSettingsToUi();
    document.querySelectorAll(".set-nav-item").forEach((n) => n.classList.remove("active"));
    document.querySelectorAll(".set-pane").forEach((p) => p.classList.add("hidden"));
    const perfNav = document.querySelector('.set-nav-item[data-pane="panePerformance"]');
    if (perfNav) perfNav.classList.add("active");
    if ($("panePerformance")) $("panePerformance").classList.remove("hidden");
    const panesEl = document.querySelector(".settings-panes");
    if (panesEl) panesEl.scrollTop = 0;
    $("modalSettingsBackdrop").classList.remove("hidden");
    postToNative({ type: "focus_webview" });
    syncHitRegions();
  };

  if ($("btnCopyCliPreview")) {
    $("btnCopyCliPreview").addEventListener("click", () => {
      const txt = $("setCliPreview").value || "";
      if (navigator.clipboard && txt) {
        navigator.clipboard.writeText(txt);
        showToast("Command copied to clipboard");
      }
    });
  }

  if ($("ceBoundPackages")) {
    $("ceBoundPackages").addEventListener("input", (e) => {
      if (!editorDraft) return;
      editorDraft.boundPackages = e.target.value
        .split(",")
        .map((s) => s.trim())
        .filter((s) => s.length > 0);
    });
  }
  if ($("btnBindCurrentApp")) {
    $("btnBindCurrentApp").addEventListener("click", () => {
      if (!editorDraft) return;
      if (!state.activeGamePkg) {
        showToast("Open an app/game on phone first");
        return;
      }
      const list = editorDraft.boundPackages || [];
      if (!list.includes(state.activeGamePkg)) list.push(state.activeGamePkg);
      editorDraft.boundPackages = list;
      $("ceBoundPackages").value = list.join(", ");
    });
  }

  $("btnSettingsClose").addEventListener("click", () => {
    $("modalSettingsBackdrop").classList.add("hidden");
    syncHitRegions();
  });

  document.querySelectorAll(".set-nav-item").forEach((nav) => {
    nav.addEventListener("click", () => {
      document.querySelectorAll(".set-nav-item").forEach((n) => n.classList.remove("active"));
      document.querySelectorAll(".set-pane").forEach((p) => p.classList.add("hidden"));
      nav.classList.add("active");
      const paneId = nav.getAttribute("data-pane");
      $(paneId).classList.remove("hidden");
      $("btnRestoreShortcuts").classList.toggle("hidden", paneId !== "paneShortcuts");
      $("settingsFooter").classList.toggle("hidden", paneId === "paneUserData" || paneId === "paneAbout");
    });
  });

  $("btnSaveSettings").addEventListener("click", () => {
    const nextSettings = collectSettingsFromUi();
    state.settings = nextSettings;
    postToNative({ type: "save_settings", settings: nextSettings });
  });

  $("btnSetCloseBgApps").addEventListener("click", () => postToNative({ type: "trim_memory" }));
  $("btnSetClearCache").addEventListener("click", () => postToNative({ type: "clear_app_cache" }));
  $("btnResetDispSize").addEventListener("click", () => postToNative({ type: "reset_display_size" }));
  $("btnDetectEncoders").addEventListener("click", () => postToNative({ type: "detect_encoders" }));
  $("setEncoderPreset").addEventListener("change", (e) => {
    const mode = e.target.value;
    if (!mode) {
      $("setVideoEncoder").value = "";
    } else if (mode === "software") {
      const sw = (state.detectedEncoders || []).find((x) => /android|google|sw|software/i.test(x)) || "c2.android.avc.encoder";
      $("setVideoEncoder").value = sw;
    } else if (mode === "hardware") {
      const hw = (state.detectedEncoders || []).find((x) => !/android|google|sw|software/i.test(x)) || "";
      $("setVideoEncoder").value = hw;
    } else {
      $("setVideoEncoder").value = mode;
    }
    renderDetectedEncodersList();
    updateCliPreview();
  });
  ["setDispMaxSize", "setVideoBitrate", "setVideoCodec", "setVideoBuffer", "setAudioCodec", "setVideoEncoder"].forEach((id) => {
    $(id).addEventListener("input", updateCliPreview);
    $(id).addEventListener("change", updateCliPreview);
  });
  document.querySelectorAll('input[name="inputProtocol"]').forEach((r) => r.addEventListener("change", updateCliPreview));

  document.querySelectorAll(".msi-keybind").forEach((inp) => {
    inp.addEventListener("keydown", (e) => {
      e.preventDefault();
      e.stopPropagation();
      if (["Control", "Shift", "Alt", "Meta"].includes(e.key)) return;
      const parts = [];
      if (e.ctrlKey) parts.push("Ctrl");
      if (e.shiftKey) parts.push("Shift");
      if (e.altKey) parts.push("Alt");
      let k = e.key;
      if (k === "PageUp") k = "PgUp";
      else if (k === "PageDown") k = "PgDn";
      else if (k === "ArrowUp") k = "Up";
      else if (k === "ArrowDown") k = "Down";
      else if (k === "ArrowLeft") k = "Left";
      else if (k === "ArrowRight") k = "Right";
      else if (k === " ") k = "Space";
      else if (k.length === 1) k = k.toUpperCase();
      parts.push(k);
      inp.value = parts.join(" + ");
    });
  });

  $("btnBrowseMediaFolder").addEventListener("click", () => postToNative({ type: "browse_media_folder" }));
  $("btnRestoreShortcuts").addEventListener("click", () => postToNative({ type: "restore_default_shortcuts" }));
  $("btnSendFileToDevice").addEventListener("click", () => postToNative({ type: "send_file_to_device" }));
  $("btnFreeUpSpace").addEventListener("click", () => postToNative({ type: "free_up_space" }));
  $("btnCreateBackup").addEventListener("click", () => postToNative({ type: "create_backup" }));
  $("btnRestoreBackup").addEventListener("click", () => postToNative({ type: "restore_backup" }));
  $("btnScanDevices").addEventListener("click", () => postToNative({ type: "scan_devices" }));
  $("btnRestartAdb").addEventListener("click", () => postToNative({ type: "restart_adb" }));
  $("btnCheckUpdates").addEventListener("click", () => postToNative({ type: "check_updates" }));
  // Home Launcher, Mirror, & Recent Apps Carousel Controls
  $("btnRefreshApps").addEventListener("click", () => {
    showToast("Refreshing apps & icons from phone...");
    postToNative({ type: "refresh_apps" });
  });
  $("btnOpenFullMirror").addEventListener("click", () => {
    postToNative({ type: "set_view_mode", mode: "mirror" });
  });
  $("btnOthersClose").addEventListener("click", () => {
    $("modalOthersBackdrop").classList.add("hidden");
    syncHitRegions();
  });
  $("inputOthersSearch").addEventListener("input", renderOthersGrid);

  // Horizontal mouse-wheel scrolling + clear all for Android Recent Apps carousel
  $("recentsCarousel").addEventListener("wheel", (e) => {
    if (e.deltaY !== 0) {
      e.preventDefault();
      $("recentsCarousel").scrollLeft += e.deltaY;
    }
  }, { passive: false });
  $("recentsOverlay").addEventListener("click", (e) => {
    if (e.target === $("recentsOverlay") || e.target === $("recentsEmptyMsg")) {
      closeRecents();
    }
  });
  $("btnClearAllRecents").addEventListener("click", (e) => {
    e.stopPropagation();
    const pkgs = (state.recentTasks || []).map((t) => t.packageName);
    if (pkgs.length > 0) {
      postToNative({ type: "clear_recent_apps", packages: pkgs });
    }
    state.recentTasks = [];
    closeRecents();
    showToast("Cleared recent apps");
  });

  window.addEventListener("keydown", (e) => {
    if (e.key === "Escape") {
      if (listeningBindHandler) return;
      closeAllPopovers();
      closeRecents();
      $("modalMacroBackdrop").classList.add("hidden");
      $("modalSettingsBackdrop").classList.add("hidden");
      $("modalOthersBackdrop").classList.add("hidden");
      if (state.controlsEditorOpen) {
        closeControlsEditorOverlay();
      }
      renderKeyBadges();
      syncHitRegions();
    }
  });

  window.addEventListener("resize", () => {
    layoutSidebarOverflow();
    renderRecentsCarousel();
    renderKeyBadges();
    if (state.controlsEditorOpen) renderControlsEditor();
    syncHitRegions();
  });

  // Native -> WebView2 message listener
  if (window.chrome && window.chrome.webview) {
    window.chrome.webview.addEventListener("message", (event) => {
      const msg = typeof event.data === "string" ? JSON.parse(event.data) : event.data;
      if (!msg || !msg.type) return;

      if (msg.type === "state_sync") {
        const prevScheme = state.scheme;
        Object.assign(state, msg);
        if (state.controlsEditorOpen && (msg.scheme !== prevScheme || !editorDraft)) {
          editorDraft = cloneBindings(state.bindings);
        }
        applyState();
      } else if (msg.type === "apps_sync") {
        state.appsLoading = !!msg.loading;
        state.apps = msg.apps || [];
        if (!state.appsLoading) {
          state.appsRevision = Date.now();
        }
        renderApps();
      } else if (msg.type === "volume_sync") {
        state.volume = msg.volume ?? state.volume;
        state.muted = !!msg.muted;
        updateVolumeUi(state.volume, state.muted);
      } else if (msg.type === "fps_tick") {
        state.currentFps = Math.max(0, parseInt(msg.fps, 10) || 0);
        if (msg.macroStepCount !== undefined) {
          state.macroStepCount = msg.macroStepCount;
          updateMacroHud();
        }
        updateViewportOverlays();
      } else if (msg.type === "battery_sync") {
        state.batteryLevel = msg.level ?? -1;
        state.batteryTempC = msg.tempC ?? 0;
        updateBatteryHint();
        updateViewportOverlays();
      } else if (msg.type === "encoders_detected") {
        state.detectedEncoders = msg.encoders || [];
        renderDetectedEncodersList();
      } else if (msg.type === "media_folder_picked") {
        $("setMediaFolder").value = msg.path || "";
      } else if (msg.type === "open_settings") {
        openSettingsModal();
      } else if (msg.type === "open_controls_editor") {
        openControlsEditorOverlay();
      } else if (msg.type === "show_recents") {
        state.recentTasks = msg.tasks || [];
        state.recentsOpen = true;
        renderRecentsCarousel();
      } else if (msg.type === "device_status") {
        state.connected = !!msg.connected;
        state.serial = msg.serial || "";
        state.deviceName = msg.deviceName || "";
        if (!state.connected) {
          state.apps = [];
          closeRecents();
        }
        applyState();
      } else if (msg.type === "dismiss_popovers") {
        closeAllPopovers();
      } else if (msg.type === "toast") {
        showToast(msg.text || "");
      }
    });
  }

  applyState();
  postToNative({ type: "ui_ready" });
})();
