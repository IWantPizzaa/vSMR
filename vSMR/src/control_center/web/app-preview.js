"use strict";

  // Simulation is disposable UI state. Only the native, read-only preview
  // request sees these fields. They never enter a profile, draft or snapshot.
  const simulationPanel = $("#ruleSimulator");
  let previewTimer, previewRequest;
  const previewFields = [
    ["callsign", "Callsign"], ["deprwy", "Departure runway"], ["sid", "SID"],
    ["scratchpad", "Scratchpad"], ["holdingpoint", "Holding point"], ["gs", "Speed (kt)"],
    ["tobt", "TOBT (min)"], ["tsat", "TSAT (min)"], ["tobtState", "TOBT source", ["CONFIRMED", "GUESS", "FLIGHTPLAN"]],
    ["origin", "Origin"], ["dest", "Destination"], ["arvrwy", "Arrival runway"],
    ["actype", "Aircraft type"], ["wake", "Wake"], ["flightlevel", "Flight level"],
    ["groundstatus", "Ground status"], ["clearance", "Clearance", ["true", "false"]], ["released", "Released", ["true", "false"]],
    ["vsid_sid", "vSID SID"], ["vsid_rwy", "vSID runway"], ["vsid_cfl", "vSID cleared level"],
    ["language", "Language"], ["uk_stand", "Stand"], ["remark", "Remark"], ["ssr", "Squawk"],
    ...[...RULE_FIELDS, ...RULE_COMPAT_FIELDS].filter(field => field.time && !["cdm.tobt", "cdm.tsat"].includes(field.id))
      .map(field => [field.id.slice(4), field.id.slice(4).toUpperCase() + " (min)"]),
    ["deice", "De-icing"], ["tobt_set_by", "TOBT set by"], ["manual_ctot", "Manual CTOT", ["", "true", "false"]],
    ["flow_restriction", "Flow restriction"], ["ecfmp_restriction", "ECFMP restriction"]
  ];

  function sampleFlight(entry) {
    const arrival = entry.scope === "arrival", airborne = entry.status.startsWith("air");
    const airport = state.airport || "LFPG";
    return {
      scope: entry.scope, status: entry.status, callsign: "AFR123", actype: "A320", wake: "M", ssr: "4521",
      groundstatus: ["push", "stup", "taxi", "lnup", "depa"].includes(entry.status) ? entry.status.toUpperCase() : "",
      origin: arrival ? "LFML" : airport, dest: arrival ? airport : "LFML", deprwy: "26R", arvrwy: "26L",
      gs: airborne ? 145 : entry.status === "taxi" ? 14 : 0, flightlevel: airborne ? 33 : 0,
      sid: "ERIXU7H", holdingpoint: "T5", scratchpad: "B12", uk_stand: "B12", language: "FR", remark: "OK",
      vsid_sid: "ERIXU7H", vsid_rwy: "26R", vsid_cfl: "050", clearance: "true", released: "false",
      tobt: -3, tsat: -4, ttot: -18, tobtState: "CONFIRMED"
    };
  }

  function buildSampleFields(entry) {
    const sample = sampleFlight(entry);
    $("#simulationFields").replaceChildren();
    $("#simulationExtra").replaceChildren();
    previewFields.forEach(([key, title, choices], index) => {
      const label = document.createElement("label");
      label.className = "field";
      const caption = document.createElement("span");
      caption.textContent = title;
      const control = document.createElement(choices ? "select" : "input");
      control.dataset.sample = key;
      if (choices) choices.forEach(value => control.add(new Option(value || "Missing", value)));
      else if (["gs", "flightlevel"].includes(key) || ruleFieldDefinition("cdm." + key)?.time) {
        // Native number constraints would participate in Save validation.
        control.type = "text";
        control.inputMode = "numeric";
        control.dataset.minimum = ["gs", "flightlevel"].includes(key) ? "0" : "-1440";
        control.maxLength = 6;
        control.placeholder = "Missing";
      } else {
        control.type = "text";
        control.maxLength = 64;
        control.autocomplete = "off";
      }
      control.value = sample[key] ?? "";
      label.append(caption, control);
      $(index < 9 ? "#simulationFields" : "#simulationExtra").append(label);
    });
  }

  function simulationEntry() {
    const definitions = tagDefinitions();
    // Status filters can match even when a profile uses the default layout.
    for (const [scope, statuses] of Object.entries({
      departure: ["nsts", "nofpl", "stup", "push", "taxi", "lnup", "depa", "airdep"],
      arrival: ["nofpl", "airarr"]
    })) {
      const base = definitions.find(entry => entry.id === scope + ":default");
      if (!base) continue;
      for (const status of statuses) {
        const id = scope + ":" + status;
        if (definitions.some(entry => entry.id === id)) continue;
        definitions.push({ ...base, status, id, label: RULE_STATUS_LABELS[status],
          color: tagDefinitionColor(activeProfile(), scope, status) });
      }
    }
    const select = $("#simulationTag");
    const previous = select.value || state.ui.selectedTagId;
    if (definitions.map(entry => entry.id).join("|") !== select.dataset.options) {
      select.dataset.options = definitions.map(entry => entry.id).join("|");
      select.replaceChildren(...definitions.map(item => new Option(item.group + " / " + item.label, item.id)));
    }
    const selected = definitions.find(entry => entry.id === previous) || definitions[0];
    if (!selected) return null;
    select.value = selected.id;
    if (!$("#simulationFields").childElementCount) buildSampleFields(selected);
    return selected;
  }

  function previewActive(simulate) {
    return state.ui.page === "display" && state.ui.profileTab === (simulate ? "rules" : "tags") &&
      (!simulate || simulationPanel.open);
  }

  function previewMessage(simulate, message, clear = false) {
    $(simulate ? "#simulationStatus" : "#tagPreviewStatus").textContent = message;
    if (clear) {
      const ids = simulate ? ["simulationPreview", "simulationTrace"] : ["tagPreviewNormal", "tagPreviewDetailed"];
      ids.forEach(id => $("#" + id).replaceChildren());
    }
  }

  function scheduleTagPreview(simulate = false) {
    if (!previewActive(simulate)) return;
    clearTimeout(previewTimer);
    previewRequest = null;
    previewTimer = setTimeout(() => {
      if (!previewActive(simulate)) return;
      const entry = simulate ? simulationEntry() : tagDefinitions().find(item => item.id === state.ui.selectedTagId);
      if (!entry) return previewMessage(simulate, "No tag definition", true);
      const sample = sampleFlight(entry);
      if (simulate) {
        if (!$("#ruleValidationMessage").hidden) return previewMessage(true, "Correct the rule before testing.", true);
        for (const control of $$("[data-sample]", simulationPanel)) {
          const { sample: key, minimum } = control.dataset;
          const value = control.value.trim();
          if (minimum != null) {
            if (value && (!/^[+-]?\d+$/.test(value) || Number(value) < Number(minimum) || Number(value) > 1440))
              return previewMessage(true, "Enter whole numbers between " + minimum + " and 1440.", true);
            sample[key] = value ? Number(value) : null;
          } else {
            if (/[^ -~]/.test(value)) return previewMessage(true, "Use ASCII characters in sample fields.", true);
            sample[key] = value;
          }
        }
      }
      const profile = activeProfile(), modes = profile.filters?.display_modes;
      const mode = modes?.items?.find(item => item.name === modes.active);
      const disabled = mode?.structured_rules === false || mode?.structured_rules_enabled === false;
      const rules = !simulate && disabled ? [] : (profile.rules?.items || []).map(normalizeClipboardRule);
      const invalid = rules.indexOf(null);
      if (invalid >= 0) return previewMessage(simulate, "Correct rule " + (invalid + 1) + " before previewing.", true);
      const section = profile.labels[entry.scope];
      const inherits = obj => obj?.definition_detailed_inherits_normal ?? obj?.definition_detailed_same_as_definition;
      const normal = entry.target.definition ?? section.definition ?? [];
      const lines = tagDefinitionContent({
        definition: normal,
        definition_detailed: entry.target.definition_detailed ?? entry.target.definitionDetailled ??
          section.definition_detailed ?? section.definitionDetailled ?? normal,
        definition_detailed_inherits_normal: inherits(entry.target) ?? inherits(section) ?? inherits(profile.labels)
      });
      const id = postBridge("preview.rules", { rules, sample, lines });
      if (!id) return previewMessage(simulate, "Preview unavailable", true);
      previewRequest = { id, simulate, entry, rules, disabled };
      previewMessage(simulate, "Evaluating...");
      previewTimer = setTimeout(() => {
        if (previewRequest?.id !== id) return;
        previewRequest = null;
        previewMessage(simulate, "Preview requires a connected vSMR runtime.", true);
      }, 3500);
    }, 100);
  }

  function previewColor(color, fallback) {
    return isColorObject(color) ? colorToHex(color) + Math.round(clamp(color.a ?? 255, 0, 255)).toString(16).padStart(2, "0") : fallback;
  }

  function paintSample(stage, view, entry, icon) {
    stage.replaceChildren();
    const { labels = {}, font = {} } = activeProfile();
    const section = labels[entry.scope] || {};
    const text = entry.status.startsWith("air") ? section.text_airborne_color : section.text_on_ground_color;
    if (icon) {
      const indicator = document.createElement("span");
      indicator.className = "simulation-icon";
      indicator.style.backgroundColor = previewColor(icon);
      indicator.title = "Aircraft icon " + colorToHex(icon);
      stage.append(indicator);
    }
    if (!view?.lines?.length) {
      stage.append("No visible fields");
      return;
    }
    const tag = document.createElement("div");
    tag.className = "preview-tag";
    const slot = ["one", "two", "three", "four", "five"][Math.round(clamp(font.label_font_size ?? 1, 1, 5)) - 1];
    tag.style.fontFamily = font.font_name || "Arial";
    tag.style.fontSize = clamp(font.sizes?.[slot] ?? 10, 6, 144) + "px";
    tag.style.fontWeight = font.weight === "Bold" ? "bold" : "normal";
    tag.style.fontStyle = font.weight === "Italic" ? "italic" : "normal";
    tag.style.color = previewColor(view.color || text || section.text_color, "#ffffff");
    const background = previewColor(view.background || entry.color, "#357ebb");
    const styleBackground = node => {
      node.style.backgroundColor = background;
      if (labels.rounded_corners) node.style.borderRadius = "0.28em";
    };
    if (!labels.fit_background_to_text) styleBackground(tag);
    for (const row of view.lines) {
      const line = document.createElement("div");
      if (labels.fit_background_to_text) styleBackground(line);
      for (const item of row) {
        const part = document.createElement("span");
        part.textContent = item.text;
        if (item.bold) part.style.fontWeight = "bold";
        if (item.color) part.style.color = previewColor(item.color);
        if (item.background) part.style.backgroundColor = previewColor(item.background);
        if (item.blink) part.className = "preview-blink";
        line.append(part);
      }
      tag.append(line);
    }
    stage.append(tag);
  }

  function paintTrace(request, matches, detail) {
    const trace = $("#simulationTrace");
    trace.replaceChildren();
    let tagStopped = false, iconStopped = false, count = 0;
    request.rules.forEach((rule, index) => {
      const row = document.createElement("li"), matched = matches.includes(index);
      const applies = rule.detail === "any" || rule.detail === detail;
      const tag = matched && applies && !tagStopped;
      const icon = matched && !iconStopped && (rule.stop_processing || rule.effects.some(effect => effect.type === "target_color"));
      const effects = rule.effects.filter(effect => effect.type === "target_color" ? icon : tag)
        .map(effect => [RULE_EFFECT_LABELS[effect.type], effect.field, effect.color ? colorToHex(effect.color) : String(effect.value)].filter(Boolean).join(" "));
      const reason = !rule.enabled ? "Disabled" : tagStopped && iconStopped ? "Skipped" :
        !matched ? "No match" : effects.length ? effects.join(", ") :
          !applies ? "Other detail" : "Skipped";
      if (effects.length) { count++; row.classList.add("applied-rule"); }
      const stop = rule.stop_processing && (tag || icon);
      row.textContent = ruleLabel(rule, index) + " \u00b7 " + reason +
        (stop ? " \u00b7 Stop" + (tag && icon ? "" : tag ? " (tag)" : " (icon)") : "");
      if (stop) {
        tagStopped ||= tag;
        iconStopped ||= icon;
      }
      trace.append(row);
    });
    return count + " of " + request.rules.length + " applied" + (request.disabled ? " \u00b7 Rules off in active mode" : "");
  }

  function receiveRulePreview(responseId, payload) {
    if (!previewRequest || previewRequest.id !== responseId) return;
    clearTimeout(previewTimer);
    const request = previewRequest;
    previewRequest = null;
    const { simulate, entry } = request;
    if (!previewActive(simulate)) return;
    if (payload?.error || !payload?.normal || !payload?.detailed || !Array.isArray(payload.matches))
      return previewMessage(simulate, payload?.error || "No simulation result", true);
    if (simulate) {
      const detail = $("#simulationDetail").value;
      paintSample($("#simulationPreview"), payload[detail], entry, payload.icon);
      previewMessage(true, paintTrace(request, payload.matches, detail));
    } else {
      paintSample($("#tagPreviewNormal"), payload.normal, entry);
      paintSample($("#tagPreviewDetailed"), payload.detailed, entry);
      previewMessage(false, entry.group + " / " + entry.label + (request.disabled ? " \u00b7 Rules off" : ""));
    }
  }

  simulationPanel.addEventListener("toggle", () => {
    if (simulationPanel.open) {
      simulationEntry();
      scheduleTagPreview(true);
    } else if (previewRequest?.simulate) {
      clearTimeout(previewTimer);
      previewRequest = null;
    }
  });
  $("#simulationReset").addEventListener("click", () => {
    const entry = simulationEntry();
    if (entry) buildSampleFields(entry);
    scheduleTagPreview(true);
  });
  simulationPanel.addEventListener("input", () => scheduleTagPreview(true));
  simulationPanel.addEventListener("change", event => {
    if (event.target.id === "simulationTag") {
      const entry = simulationEntry();
      if (entry) {
        const sample = sampleFlight(entry);
        for (const key of ["groundstatus", "gs", "flightlevel", "origin", "dest"])
          $('[data-sample="' + key + '"]', simulationPanel).value = sample[key];
      }
    }
    scheduleTagPreview(true);
  });
