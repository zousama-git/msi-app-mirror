(async () => {
  const loadPartial = async (targetId, url) => {
    const host = $(targetId);
    if (!host) return;
    try {
      const res = await fetch(url);
      if (res.ok) host.innerHTML = await res.text();
    } catch (_) {}
  };
  await Promise.all([
    loadPartial("partialMacroModal", "partials/macro_modal.html"),
    loadPartial("partialSettingsModal", "partials/settings_modal.html"),
    loadPartial("partialControlsEditor", "partials/controls_editor.html"),
  ]);
  for (const fn of window.MSI_ON_READY) { fn(); }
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
