"use strict";

  let transfer = null;
  let importReview = null;

  function renderTransferButtons() {
    const unavailable = state.settings.managedProfiles === false || state.settings.dataHealth?.profilesHealthy === false;
    for (const id of ["#configImport", "#configExport"]) {
      const button = $(id);
      button.disabled = unavailable || !!transfer;
      button.title = unavailable ? "Select healthy managed settings first"
        : id === "#configExport" ? "Save personal settings to a JSON file"
        : "Review and merge settings from an export or a personal config.json";
    }
    $("#diagnosticExport").disabled = !!transfer;
  }

  function canTransfer() {
    return hostAuthoritativeReady && !pending.resource && !pending.reload && !pending.save &&
      !splitAvisoContext && !runtimeCommandPending.size && !state.externalEditConflict &&
      !hasAutosaveWork() && state.settings.managedProfiles !== false &&
      state.settings.dataHealth?.profilesHealthy !== false;
  }

  function startTransfer(type) {
    if (transfer || importReview) return;
    if (type !== "diagnostics.export" && (!stageFocusedEditorValue() || !canTransfer())) {
      showToast("Finish saving or revert your edits before transferring settings.", "error");
      return;
    }
    if (type === "diagnostics.export" && !window.confirm(
      "Export a local support report with the current airport, version, settings health, connection status and rendering statistics? It excludes names, paths, credentials and message contents.")) return;
    const revision = state.configRevision || "";
    const id = postBridge(type, { configRevision: revision });
    if (!id) return;
    transfer = { id, revision, type };
    renderTransferButtons();
  }

  function discardReview() {
    if (!importReview) return;
    postBridge("config.discard", importReview);
    importReview = null;
  }

  function handleToolsMessage(message) {
    const id = String(message.requestId || message.id || "");
    const payload = message.payload || {};
    if (message.type === "preview.result") {
      receiveRulePreview(id, payload);
      return true;
    }
    if (!transfer || id !== transfer.id) return false;
    const operation = transfer;
    transfer = null;
    renderTransferButtons();
    if (message.type === "config.review" && operation.type === "config.import") {
      importReview = { importId: id, configRevision: operation.revision };
      if (!canTransfer() || operation.revision !== state.configRevision) {
        discardReview();
        showToast("Your settings changed. Select the file again.", "error");
        return true;
      }
      const labels = { profiles: "Profiles", hidden_profiles: "Hidden profiles", metadata: "Metadata and presets",
        airports: "Airport preferences", aviso: "AVISO edits", aviso_display_defaults: "Global map appearance",
        aviso_airport_palette_defaults: "Palette defaults", runway_group_visibility: "Runway groups", pdc: "TSAT airports" };
      $("#configImportSummary").textContent = [ [payload.profiles, "profile records"], [payload.airports, "airports"], [payload.aviso, "map overrides"] ]
        .filter(([count]) => count > 0).map(([count, label]) => count + " " + label).join(" · ") || "Personal settings";
      $("#configImportSections").textContent = (payload.sections || []).map(key => labels[key] || key).join(", ");
      $("#configImportDialog").showModal();
      return true;
    }
    if (message.type === "state.ack") {
      if (payload.message && payload.message !== "Cancelled") showToast(payload.message);
      return true;
    }
    return false;
  }

  $("#configImport").addEventListener("click", () => startTransfer("config.import"));
  $("#configExport").addEventListener("click", () => startTransfer("config.export"));
  $("#diagnosticExport").addEventListener("click", () => startTransfer("diagnostics.export"));
  $("#configImportDialog").addEventListener("close", discardReview);
  $("#configImportConfirm").addEventListener("click", () => {
    const review = importReview;
    if (!review || !canTransfer() || state.configRevision !== review.configRevision) {
      $("#configImportDialog").close();
      showToast("Your settings changed. Select the file again.", "error");
      return;
    }
    pending.reload = postBridge("config.apply", review);
    if (!pending.reload) return;
    importReview = null;
    $("#configImportDialog").close();
    armPendingTimeout("reload", pending.reload);
    updateCommandState();
  });
