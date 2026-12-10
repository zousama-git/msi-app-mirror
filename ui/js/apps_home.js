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
