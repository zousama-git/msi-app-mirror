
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
window.MSI_ON_READY.push(() => {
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

});
