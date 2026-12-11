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
    $("modalSettingsBackdrop").classList.remove("hidden");
    postToNative({ type: "focus_webview" });
    syncHitRegions();
  };
window.MSI_ON_READY.push(() => {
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
});
