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
window.MSI_ON_READY.push(() => {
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

});
