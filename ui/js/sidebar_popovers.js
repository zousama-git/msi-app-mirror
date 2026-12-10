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
window.MSI_ON_READY.push(() => {
  document.querySelectorAll("[data-tip]").forEach((btn) => {
    btn.addEventListener("mouseenter", () => showTooltip(btn));
    btn.addEventListener("mouseleave", hideTooltip);
  });

  // Toast Notification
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

});
