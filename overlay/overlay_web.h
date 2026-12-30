#pragma once

#include "options.h"

#include <string>
#include <string_view>

namespace sladar::overlay {

// Stylesheet injected into the full-monitor click-through overlay WebView.
// Hides Sladar's browser chrome so only the transparent canvas (boxes or radar) renders.
inline constexpr const char* overlay_view_stylesheet = R"sladar_css(
html {
  background: transparent !important;
}
.topbar, #side-panel, #map-controls, #empty-state, #diagnostic {
  opacity: 0 !important;
  visibility: hidden !important;
  pointer-events: none !important;
}
#sladar-overlay-boxes {
  position: fixed;
  inset: 0;
  width: 100%;
  height: 100%;
  z-index: 20;
  pointer-events: none;
  display: none;
}
html.sladar-overlay-box-mode #radar {
  visibility: hidden !important;
}
html.sladar-overlay-box-mode #sladar-overlay-boxes {
  display: block;
}
)sladar_css";

// Default JSON config used exclusively by the overlay (never touches browser localStorage).
inline constexpr const char* default_overlay_config_json =
    R"sladar_json({"version":1,"source":{"mode":"web","pollMs":4},"radar":{"enemies":true,"teammates":true,"cones":false,"names":true,"health":true,"armor":true,"weapons":false,"grenades":true,"equipment":true,"bomb":true,"spotted":true,"boxes":true,"boxFov":90,"rotate":false,"follow":false,"highContrast":false,"reduceMotion":false,"highRefresh":false,"transparentBackground":true,"competitiveColors":false,"zoom":1,"maxRange":0,"density":"comfortable","map":"","colors":{"local":"#63edc1","team":"#61c7e8","enemy":"#ef7379","dead":"#73838a","unknown":"#b5c2cc","item":"#f0b56b"}},"box":{"color":{"r":239,"g":115,"b":121,"a":255},"showName":true,"showDistance":true,"showWeapon":false,"nameColor":{"r":231,"g":240,"b":242,"a":255},"showHealthbar":true,"healthbarCopyBox":false,"showCrosshair":true,"lineWidth":1.5}})sladar_json";

// User script injected at DOCUMENT_START into the click-through overlay WebView.
// 1. Redirects localStorage['sladar.settings.v1'] into memory so browser settings are never touched.
// 2. Taps Sladar's single EventSource('/api/stream') to feed the enhanced RGBA box renderer and the ImGui menu.
// 3. Syncs live settings from the ImGui menu into both web/app.js controls (2D radar) and the custom box canvas.
// 4. Proxies same-origin /api/lan and /api/funnel requests for the ImGui menu's Hosting tab.
inline std::string build_overlay_init_script(std::string_view initial_config_json) {
    std::string safe_json;
    safe_json.reserve(initial_config_json.size());
    for (unsigned char ch : initial_config_json) {
        if (ch == '\\') {
            safe_json += "\\\\";
        } else if (ch == '\'') {
            safe_json += "\\'";
        } else if (ch == '\n' || ch == '\r') {
            continue;
        } else if (ch == '<') {
            safe_json += "\\u003c";
        } else if (ch == '>') {
            safe_json += "\\u003e";
        } else {
            safe_json.push_back(static_cast<char>(ch));
        }
    }

    return R"sladar_js(
(() => {
  'use strict';

  const SETTINGS_KEY = 'sladar.settings.v1';
  const BOX_EYE_HEIGHT = 64;
  const BOX_HEIGHT = 72;
  const BOX_HALF_WIDTH = 16;
  const BOX_NEAR = 8;
  const STALE_AFTER_MS = 3000;

  const DEFAULT_CONFIG = )sladar_js" +
           std::string{default_overlay_config_json} + R"sladar_js(;

  function clampInt(val, lo, hi, fallback) {
    const n = Number(val);
    return Number.isFinite(n) ? Math.max(lo, Math.min(hi, Math.round(n))) : fallback;
  }

  function sanitizeRgba(src, fb) {
    return {
      r: clampInt(src?.r, 0, 255, fb.r),
      g: clampInt(src?.g, 0, 255, fb.g),
      b: clampInt(src?.b, 0, 255, fb.b),
      a: clampInt(src?.a, 0, 255, fb.a)
    };
  }

  function mergeConfig(raw) {
    const cfg = {
      version: 1,
      source: { ...DEFAULT_CONFIG.source },
      radar: { ...DEFAULT_CONFIG.radar, colors: { ...DEFAULT_CONFIG.radar.colors } },
      box: {
        ...DEFAULT_CONFIG.box,
        color: { ...DEFAULT_CONFIG.box.color },
        nameColor: { ...DEFAULT_CONFIG.box.nameColor }
      }
    };
    if (raw && typeof raw === 'object') {
      const s = raw.source;
      if (s && typeof s === 'object') {
        if (s.mode === 'memory' || s.mode === 'web') cfg.source.mode = s.mode;
        if (Number.isFinite(s.pollMs)) cfg.source.pollMs = clampInt(s.pollMs, 2, 50, DEFAULT_CONFIG.source.pollMs);
      }
      const r = raw.radar;
      if (r && typeof r === 'object') {
        for (const k of Object.keys(DEFAULT_CONFIG.radar)) {
          if (k === 'colors') continue;
          if (typeof DEFAULT_CONFIG.radar[k] === 'boolean' && typeof r[k] === 'boolean') cfg.radar[k] = r[k];
        }
        if (Number.isFinite(r.boxFov)) cfg.radar.boxFov = Math.max(60, Math.min(120, Math.round(r.boxFov)));
        if (Number.isFinite(r.zoom)) cfg.radar.zoom = Math.max(1, Math.min(4, Math.round(r.zoom * 10) / 10));
        if (Number.isFinite(r.maxRange)) cfg.radar.maxRange = Math.max(0, Math.min(500, Math.round(r.maxRange)));
        if (r.density === 'compact' || r.density === 'comfortable') cfg.radar.density = r.density;
        if (typeof r.map === 'string' && /^[a-z0-9_-]{0,128}$/i.test(r.map)) cfg.radar.map = r.map;
        if (r.colors && typeof r.colors === 'object') {
          for (const ck of Object.keys(DEFAULT_CONFIG.radar.colors)) {
            if (typeof r.colors[ck] === 'string' && /^#[\da-f]{6}$/i.test(r.colors[ck])) {
              cfg.radar.colors[ck] = r.colors[ck].toLowerCase();
            }
          }
        }
      }
      const b = raw.box;
      if (b && typeof b === 'object') {
        cfg.box.color = sanitizeRgba(b.color, DEFAULT_CONFIG.box.color);
        cfg.box.nameColor = sanitizeRgba(b.nameColor, DEFAULT_CONFIG.box.nameColor);
        if (typeof b.showName === 'boolean') cfg.box.showName = b.showName;
        if (typeof b.showDistance === 'boolean') cfg.box.showDistance = b.showDistance;
        if (typeof b.showWeapon === 'boolean') cfg.box.showWeapon = b.showWeapon;
        if (typeof b.showHealthbar === 'boolean') cfg.box.showHealthbar = b.showHealthbar;
        if (typeof b.healthbarCopyBox === 'boolean') cfg.box.healthbarCopyBox = b.healthbarCopyBox;
        if (typeof b.showCrosshair === 'boolean') cfg.box.showCrosshair = b.showCrosshair;
        if (Number.isFinite(b.lineWidth)) cfg.box.lineWidth = Math.max(1, Math.min(4, Number(b.lineWidth)));
      }
    }
    return cfg;
  }

  let config = DEFAULT_CONFIG;
  try {
    config = mergeConfig(JSON.parse(')sladar_js" +
           safe_json + R"sladar_js('));
  } catch (_) {}

  // Isolate Sladar's SETTINGS_KEY inside this overlay WebView so browser localStorage is NEVER read or written.
  let isolatedSettingsJson = JSON.stringify({ version: 1, settings: config.radar });
  try {
    const origGet = Storage.prototype.getItem;
    const origSet = Storage.prototype.setItem;
    const origRemove = Storage.prototype.removeItem;
    Storage.prototype.getItem = function(key) {
      if (String(key) === SETTINGS_KEY) return isolatedSettingsJson;
      return origGet.call(this, key);
    };
    Storage.prototype.setItem = function(key, value) {
      if (String(key) === SETTINGS_KEY) {
        isolatedSettingsJson = String(value);
        return;
      }
      return origSet.call(this, key, value);
    };
    Storage.prototype.removeItem = function(key) {
      if (String(key) === SETTINGS_KEY) {
        isolatedSettingsJson = null;
        return;
      }
      return origRemove.call(this, key);
    };
  } catch (_) {}

  // Bridge Overlay -> C++ -> ImGui Menu via document.title.
  let bridgeSeq = 0;
  function sendToHost(kind, obj) {
    try {
      document.title = 'SLADAR_BRIDGE:' + kind + ':' + (++bridgeSeq) + ':' + JSON.stringify(obj);
    } catch (_) {}
  }

  const state = {
    snapshot: null,
    local: null,
    lastSnapshotAt: null,
    lastSequence: null,
    highestSeq: 0,
    activeStream: null,
    radarListeners: [],
    directStreamOpened: false,
    streamOpenedAt: null,
    initialSnapshotAge: 0,
    connected: false,
    attempted: false,
    mapReport: null,
    mapKeys: [],
    selectedId: null,
    width: 1,
    height: 1,
    dpr: 1,
    pending: false,
    fpsFrames: 0,
    fpsSince: 0,
    fpsHz: 0,
    lastMenuPush: 0,
    lastMenuSig: '',
    canvas: null,
    ctx: null
  };

  function rgbaCss(c, alphaScale = 1) {
    const a = Math.max(0, Math.min(1, (c.a / 255) * alphaScale));
    return `rgba(${c.r},${c.g},${c.b},${a.toFixed(3)})`;
  }

  // Smooth healthbar gradient: 100% -> vivid green, 50% -> yellow, 1% -> vivid red.
  function healthGradientCss(hp, alpha) {
    const clamped = Math.max(1, Math.min(100, hp));
    const t = (clamped - 1) / 99;
    let r, g, b;
    if (t >= 0.5) {
      const k = (t - 0.5) * 2;
      r = Math.round(242 + (46 - 242) * k);
      g = Math.round(215 + (230 - 215) * k);
      b = Math.round(79 + (107 - 79) * k);
    } else {
      const k = t * 2;
      r = Math.round(255 + (242 - 255) * k);
      g = Math.round(59 + (215 - 59) * k);
      b = Math.round(59 + (79 - 59) * k);
    }
    return `rgba(${r},${g},${b},${Math.max(0, Math.min(1, alpha)).toFixed(3)})`;
  }

  function affiliation(player) {
    if (player.local) return 'local';
    const localTeam = state.snapshot?.localTeam;
    if ((localTeam !== 2 && localTeam !== 3) || (player.team !== 2 && player.team !== 3)) return 'unknown';
    return player.team === localTeam ? 'team' : 'enemy';
  }

  function distanceFromLocal(player) {
    const local = state.local;
    if (!local) return 0;
    return Math.hypot(
      player.position.x - local.position.x,
      player.position.y - local.position.y,
      player.position.z - local.position.z
    ) * 0.0254;
  }

  function visibleEnemy(player) {
    if (!player || !player.alive || affiliation(player) !== 'enemy' || !config.radar.enemies) return false;
    if (!Number.isFinite(player.position?.x) || !Number.isFinite(player.position?.y) ||
        !Number.isFinite(player.position?.z)) return false;
    if (config.radar.maxRange && distanceFromLocal(player) > config.radar.maxRange) return false;
    return true;
  }

  // Use raw latest local yaw, pitch, and position with zero artificial interpolation lag.
  function boxCamera(local, width) {
    if (!local || !Number.isFinite(local.position?.x) || !Number.isFinite(local.position?.y) ||
        !Number.isFinite(local.position?.z) || !Number.isFinite(local.yaw) || !Number.isFinite(local.pitch)) return null;
    const radians = local.yaw * Math.PI / 180;
    const pitch = local.pitch * Math.PI / 180;
    const cp = Math.cos(pitch), sp = Math.sin(pitch);
    const cy = Math.cos(radians), sy = Math.sin(radians);
    return {
      origin: { x: local.position.x, y: local.position.y, z: local.position.z + BOX_EYE_HEIGHT },
      forward: { x: cp * cy, y: cp * sy, z: -sp },
      right: { x: sy, y: -cy, z: 0 },
      up: { x: sp * cy, y: sp * sy, z: cp },
      focal: (width / 2) / Math.tan(config.radar.boxFov * Math.PI / 360)
    };
  }

  function projectBoxPoint(point, camera, width, height) {
    const dx = point.x - camera.origin.x;
    const dy = point.y - camera.origin.y;
    const dz = point.z - camera.origin.z;
    const depth = dx * camera.forward.x + dy * camera.forward.y + dz * camera.forward.z;
    if (depth <= BOX_NEAR) return null;
    const camX = dx * camera.right.x + dy * camera.right.y + dz * camera.right.z;
    const camY = dx * camera.up.x + dy * camera.up.y + dz * camera.up.z;
    return {
      x: width / 2 + camX * camera.focal / depth,
      y: height / 2 - camY * camera.focal / depth,
      depth
    };
  }

  function enemyBox(player, camera, width, height) {
    const p = player.position;
    if (!p || !Number.isFinite(p.x) || !Number.isFinite(p.y) || !Number.isFinite(p.z)) return null;
    let left = Infinity, right = -Infinity, top = Infinity, bottom = -Infinity, depth = Infinity;
    for (const z of [p.z, p.z + BOX_HEIGHT]) {
      for (const x of [p.x - BOX_HALF_WIDTH, p.x + BOX_HALF_WIDTH]) {
        for (const y of [p.y - BOX_HALF_WIDTH, p.y + BOX_HALF_WIDTH]) {
          const projected = projectBoxPoint({ x, y, z }, camera, width, height);
          if (!projected) return null;
          left = Math.min(left, projected.x);
          right = Math.max(right, projected.x);
          top = Math.min(top, projected.y);
          bottom = Math.max(bottom, projected.y);
          depth = Math.min(depth, projected.depth);
        }
      }
    }
    if (!(right - left <= width * 3 && bottom - top <= height * 3)) return null;
    const clamped = {
      player, depth,
      distance: Math.hypot(p.x - camera.origin.x, p.y - camera.origin.y,
        p.z + BOX_HEIGHT / 2 - camera.origin.z) * 0.0254,
      left: Math.max(0, left), right: Math.min(width, right),
      top: Math.max(0, top), bottom: Math.min(height, bottom)
    };
    return clamped.right - clamped.left >= 2 && clamped.bottom - clamped.top >= 2 ? clamped : null;
  }

  function drawEnemyBox(ctx, box) {
    const { player, left, top, right, bottom } = box;
    const w = right - left;
    const h = bottom - top;
    const boxCol = config.box.color;
    const boxAlpha = boxCol.a / 255;

    ctx.strokeStyle = rgbaCss(boxCol);
    ctx.lineWidth = config.box.lineWidth;
    ctx.strokeRect(left, top, w, h);

    const corner = Math.max(5, Math.min(12, Math.min(w, h) * 0.25));
    ctx.strokeStyle = `rgba(255,255,255,${boxAlpha.toFixed(3)})`;
    ctx.lineWidth = Math.max(1.5, config.box.lineWidth + 0.5);
    ctx.beginPath();
    ctx.moveTo(left, top + corner); ctx.lineTo(left, top); ctx.lineTo(left + corner, top);
    ctx.moveTo(right - corner, top); ctx.lineTo(right, top); ctx.lineTo(right, top + corner);
    ctx.moveTo(left, bottom - corner); ctx.lineTo(left, bottom); ctx.lineTo(left + corner, bottom);
    ctx.moveTo(right - corner, bottom); ctx.lineTo(right, bottom); ctx.lineTo(right, bottom - corner);
    ctx.stroke();

    if (player.id === state.selectedId) {
      ctx.strokeStyle = '#ffffff';
      ctx.lineWidth = 1;
      ctx.setLineDash([4, 3]);
      ctx.strokeRect(left - 4, top - 4, w + 8, h + 8);
      ctx.setLineDash([]);
    }

    if (config.box.showHealthbar) {
      const barW = 4;
      const barLeft = left - barW - 4;
      const hp = Math.max(0, Math.min(100, Number(player.health) || 0));
      const barAlpha = config.box.healthbarCopyBox ? boxAlpha : 1.0;
      ctx.fillStyle = `rgba(0,0,0,${(0.78 * barAlpha).toFixed(3)})`;
      ctx.fillRect(barLeft - 1, top - 1, barW + 2, h + 2);
      if (hp > 0) {
        const fillH = Math.max(1, h * hp / 100);
        const fillTop = bottom - fillH;
        ctx.fillStyle = config.box.healthbarCopyBox ? rgbaCss(boxCol) : healthGradientCss(hp, 1.0);
        ctx.fillRect(barLeft, fillTop, barW, fillH);
      }
    }

    const lines = [];
    if (config.box.showName) {
      const baseName = player.name || `Player ${player.id}`;
      lines.push(config.box.showDistance ? `${baseName} · ${Math.round(box.distance)} m` : baseName);
    }
    if ((config.box.showWeapon || config.radar.weapons) && player.weapon) {
      lines.push(player.weapon);
    }
    if (!lines.length) return;

    const nameCol = config.box.nameColor;
    const nameAlpha = nameCol.a / 255;
    ctx.font = '600 11px system-ui, sans-serif';
    ctx.textAlign = 'center';
    const cx = Math.max(60, Math.min(state.width - 60, (left + right) / 2));
    const baseY = Math.max(14, top - 8 - (lines.length - 1) * 13);
    lines.forEach((line, index) => {
      const y = baseY + index * 13;
      ctx.lineWidth = 3;
      ctx.strokeStyle = `rgba(4,8,10,${(0.9 * nameAlpha).toFixed(3)})`;
      ctx.strokeText(line, cx, y);
      ctx.fillStyle = index === 0 ? rgbaCss(nameCol) : rgbaCss(nameCol, 0.8);
      ctx.fillText(line, cx, y);
    });
    ctx.textAlign = 'start';
  }

  function renderBoxes() {
    if (!state.ctx) return;
    const ctx = state.ctx;
    ctx.setTransform(state.dpr, 0, 0, state.dpr, 0, 0);
    ctx.clearRect(0, 0, state.width, state.height);
    if (!config.radar.boxes || config.source.mode !== 'web') return;

    if (!config.radar.transparentBackground) {
      ctx.fillStyle = '#0d1015';
      ctx.fillRect(0, 0, state.width, state.height);
    }
    if (config.box.showCrosshair) {
      const cx = state.width / 2, cy = state.height / 2;
      ctx.strokeStyle = 'rgba(231,240,242,.45)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(cx - 12, cy); ctx.lineTo(cx - 5, cy);
      ctx.moveTo(cx + 5, cy); ctx.lineTo(cx + 12, cy);
      ctx.moveTo(cx, cy - 12); ctx.lineTo(cx, cy - 5);
      ctx.moveTo(cx, cy + 5); ctx.lineTo(cx, cy + 12);
      ctx.stroke();
    }
    const camera = boxCamera(state.local, state.width);
    if (!camera || !state.snapshot) return;
    const boxes = [];
    for (const player of state.snapshot.players) {
      if (!visibleEnemy(player)) continue;
      const box = enemyBox(player, camera, state.width, state.height);
      if (box) boxes.push(box);
    }
    boxes.sort((a, b) => b.depth - a.depth);
    for (const box of boxes) drawEnemyBox(ctx, box);
  }

  function frame(now) {
    state.pending = false;
    renderBoxes();
    if (config.source.mode === 'web' && config.radar.highRefresh) {
      state.fpsFrames += 1;
      if (state.fpsSince === 0) state.fpsSince = now;
      if (now - state.fpsSince >= 1000) {
        state.fpsHz = Math.round(state.fpsFrames * 1000 / (now - state.fpsSince));
        state.fpsFrames = 0;
        state.fpsSince = now;
        pushMenuState(true);
      }
      if (config.radar.boxes) requestDraw();
    }
  }

  function requestDraw() {
    if (state.pending || !config.radar.boxes || config.source.mode !== 'web') return;
    state.pending = true;
    requestAnimationFrame(frame);
  }

  function resizeBoxCanvas() {
    if (!state.canvas) return;
    const rect = state.canvas.getBoundingClientRect();
    state.width = Math.max(1, rect.width || window.innerWidth);
    state.height = Math.max(1, rect.height || window.innerHeight);
    state.dpr = Math.min(2, window.devicePixelRatio || 1);
    state.canvas.width = Math.round(state.width * state.dpr);
    state.canvas.height = Math.round(state.height * state.dpr);
    requestDraw();
  }

  function computeStatusSummary() {
    const lastUpdate = state.lastSnapshotAt ?? state.streamOpenedAt;
    const age = lastUpdate === null ? null : performance.now() - lastUpdate;
    const stale = state.connected && age !== null && age >= STALE_AFTER_MS;
    const fresh = state.connected && state.lastSequence !== null && !stale;
    const mode = fresh ? state.snapshot?.source : undefined;
    const degraded = fresh && Boolean(state.snapshot?.degraded);
    const feed = stale ? 'stale' : degraded ? 'degraded' : mode === 'live' || mode === 'demo' ? mode : 'offline';
    const label = feed === 'stale' ? 'Stale' : feed === 'degraded' ? 'Degraded'
      : feed === 'live' ? 'Live' : feed === 'demo' ? 'Demo'
      : !state.connected ? (state.attempted ? 'Reconnecting' : 'Connecting')
      : mode === 'waiting' ? 'Waiting for CS2' : 'Connecting';
    const boxNote = config.radar.boxes && fresh && !boxCamera(state.local, state.width)
      ? 'Local view angles unavailable; boxes need eye angles.' : '';
    return {
      feed, label,
      source: state.snapshot?.source || '',
      dataSource: 'web',
      diagnostic: state.snapshot?.diagnostic || '',
      boxNote,
      map: state.snapshot?.map || '',
      mapReport: state.mapReport,
      mapKeys: state.mapKeys,
      fpsHz: config.radar.highRefresh ? state.fpsHz : 0,
      localTeam: state.snapshot?.localTeam ?? null,
      selectedId: state.selectedId,
      players: (state.snapshot?.players || []).map((p) => ({
        id: p.id, name: p.name, team: p.team, local: p.local, alive: p.alive,
        health: p.health, armor: p.armor, weapon: p.weapon, spotted: p.spotted,
        competitiveColor: p.competitiveColor, position: p.position
      }))
    };
  }

  function pushMenuState(force = false) {
    if (config.source.mode !== 'web') return;
    const now = performance.now();
    if (!force && now - state.lastMenuPush < 250) return;
    const summary = computeStatusSummary();
    const json = JSON.stringify(summary);
    if (!force && json === state.lastMenuSig) return;
    state.lastMenuPush = now;
    state.lastMenuSig = json;
    try {
      document.title = 'SLADAR_BRIDGE:STATE:' + (++bridgeSeq) + ':' + json;
    } catch (_) {}
  }

  async function refreshMapCatalog() {
    try {
      const resp = await fetch('/api/maps', { cache: 'no-store' });
      if (!resp.ok) return;
      const keys = await resp.json();
      if (Array.isArray(keys)) {
        state.mapKeys = [...new Set(keys.filter((k) => typeof k === 'string' && /^[a-z0-9_-]{1,128}$/i.test(k)))];
        pushMenuState(true);
      }
    } catch (_) {}
  }

  function normalizeSequence(snap) {
    const seq = Number.isSafeInteger(snap.sequence) ? snap.sequence : 0;
    state.highestSeq = Math.max(state.highestSeq + 1, seq);
    snap.sequence = state.highestSeq;
    return snap;
  }

  // Tap Sladar's single EventSource('/api/stream') without creating a second SSE connection.
  // In Direct Memory mode, suppresses web SSE radar events so C++ direct snapshots drive 2D radar cleanly.
  const NativeEventSource = window.EventSource;
  if (typeof NativeEventSource === 'function') {
    window.EventSource = function(url, init) {
      const es = new NativeEventSource(url, init);
      if (String(url).includes('/api/stream')) {
        state.activeStream = es;
        state.radarListeners = [];
        state.directStreamOpened = false;
        const origAdd = es.addEventListener.bind(es);
        es.addEventListener = function(type, listener, opts) {
          if (type === 'radar' && typeof listener === 'function') {
            state.radarListeners.push(listener);
            return;
          }
          return origAdd(type, listener, opts);
        };
        origAdd('open', () => {
          state.connected = true;
          state.lastSequence = null;
          state.lastMenuSig = '';
          state.streamOpenedAt = performance.now();
          state.initialSnapshotAge = 0;
          state.mapReport = null;
          void refreshMapCatalog();
          pushMenuState(true);
        });
        origAdd('error', () => {
          state.connected = false;
          state.attempted = true;
          state.lastMenuSig = '';
          requestDraw();
          pushMenuState(true);
        });
        origAdd('snapshot-age', (ev) => {
          const age = Number(ev.data);
          if (state.lastSequence === null && Number.isSafeInteger(age) && age >= 0) state.initialSnapshotAge = age;
        });
        origAdd('map-source', (ev) => {
          state.mapReport = String(ev.data || '');
          pushMenuState(true);
        });
        origAdd('radar', (ev) => {
          if (config.source.mode !== 'web') return;
          try {
            const snap = JSON.parse(ev.data);
            if (!snap || !Array.isArray(snap.players)) return;
            const first = state.lastSequence === null;
            if (!first && snap.sequence <= state.lastSequence) return;
            state.lastSequence = snap.sequence;
            const modeChanged = snap.source !== state.snapshot?.source;
            state.lastSnapshotAt = first ? performance.now() - state.initialSnapshotAge : performance.now();
            state.snapshot = snap;
            state.local = snap.players.find((p) => p.local) || null;
            if (state.radarListeners.length) {
              normalizeSequence(snap);
              const payload = JSON.stringify(snap);
              for (const listener of state.radarListeners) {
                try {
                  listener(new MessageEvent('radar', { data: payload }));
                } catch (_) {}
              }
            }
            requestDraw();
            pushMenuState(first || modeChanged);
          } catch (_) {}
        });
      }
      return es;
    };
    window.EventSource.prototype = NativeEventSource.prototype;
    Object.assign(window.EventSource, NativeEventSource);
  }

  // Called by C++ in Direct Memory + 2D Radar mode to feed direct CS2 snapshots into web/app.js.
  window.__sladarOverlayDirectSnapshot = (snap) => {
    if (config.source.mode !== 'memory' || !snap || !Array.isArray(snap.players)) return;
    if (state.activeStream && !state.directStreamOpened) {
      state.directStreamOpened = true;
      try {
        if (typeof state.activeStream.onopen === 'function') state.activeStream.onopen(new Event('open'));
      } catch (_) {}
    }
    normalizeSequence(snap);
    const encoded = JSON.stringify(snap);
    for (const listener of state.radarListeners) {
      try {
        listener(new MessageEvent('radar', { data: encoded }));
      } catch (_) {}
    }
  };

  function syncDomControl(id, value, eventName) {
    const el = document.getElementById(id);
    if (!el) return;
    if (el.type === 'checkbox') {
      if (el.checked !== Boolean(value)) {
        el.checked = Boolean(value);
        el.dispatchEvent(new Event(eventName, { bubbles: true }));
      }
    } else {
      const str = String(value);
      if (el.value !== str) {
        el.value = str;
        el.dispatchEvent(new Event(eventName, { bubbles: true }));
      }
    }
  }

  function syncRadarDom() {
    const r = config.radar;
    const checks = [
      ['show-enemies', r.enemies], ['show-teammates', r.teammates], ['show-cones', r.cones],
      ['show-names', r.names], ['show-health', r.health], ['show-armor', r.armor],
      ['show-weapons', r.weapons], ['show-grenades', r.grenades], ['show-equipment', r.equipment],
      ['show-bomb', r.bomb], ['show-spotted', r.spotted], ['show-boxes', r.boxes],
      ['rotate-map', r.rotate], ['follow-local', r.follow], ['high-contrast', r.highContrast],
      ['reduce-motion', r.reduceMotion], ['competitive-colors', r.competitiveColors],
      ['high-refresh', r.highRefresh], ['transparent-background', r.transparentBackground]
    ];
    for (const [id, val] of checks) syncDomControl(id, val, 'change');
    syncDomControl('box-fov', r.boxFov, 'input');
    syncDomControl('max-range', r.maxRange, 'input');
    syncDomControl('zoom-range', r.zoom, 'input');
    syncDomControl('density', r.density, 'change');
    syncDomControl('map-select', r.map, 'change');
    for (const ck of Object.keys(r.colors)) {
      syncDomControl(`color-${ck}`, r.colors[ck], 'input');
    }
    if (document.documentElement) {
      document.documentElement.classList.toggle('sladar-overlay-box-mode',
        Boolean(r.boxes) && config.source.mode === 'web');
    }
    if (!r.highRefresh) {
      state.fpsFrames = 0;
      state.fpsSince = 0;
      state.fpsHz = 0;
    }
  }

  window.__sladarOverlayApply = (msg) => {
    if (!msg || typeof msg !== 'object') return;
    if (msg.type === 'config' && msg.config) {
      const prevMode = config.source.mode;
      config = mergeConfig(msg.config);
      isolatedSettingsJson = JSON.stringify({ version: 1, settings: config.radar });
      syncRadarDom();
      if (config.source.mode !== prevMode) {
        state.directStreamOpened = false;
        if (config.source.mode === 'web') {
          state.lastSequence = null;
          pushMenuState(true);
        }
      }
      renderBoxes();
      requestDraw();
    } else if (msg.type === 'fit') {
      document.getElementById('zoom-fit')?.click();
    } else if (msg.type === 'select-player') {
      state.selectedId = msg.id ?? null;
      if (state.selectedId === null) {
        document.getElementById('clear-player')?.click();
      } else {
        const rosterPanel = document.getElementById('roster-panel');
        if (rosterPanel && rosterPanel.hidden) {
          document.getElementById('toggle-roster')?.click();
        }
        const btn = document.querySelector(`button[data-player-id="${CSS.escape(String(state.selectedId))}"]`);
        btn?.click();
      }
      requestDraw();
      pushMenuState(true);
    } else if (msg.type === 'ping') {
      pushMenuState(true);
    } else if (msg.type === 'hosting-req') {
      void handleHostingProxy(msg);
    }
  };

  async function handleHostingProxy(msg) {
    try {
      const hasBody = msg.payload !== undefined && msg.payload !== null;
      const resp = await fetch(msg.endpoint, {
        cache: 'no-store',
        method: hasBody ? 'POST' : 'GET',
        headers: { 'X-Sladar-Settings': '1', ...(hasBody ? { 'Content-Type': 'application/json' } : {}) },
        body: hasBody ? JSON.stringify(msg.payload) : undefined
      });
      const text = await resp.text();
      sendToHost('HOSTING_RES', { reqId: msg.reqId, ok: resp.ok, status: resp.status, body: text });
    } catch (err) {
      sendToHost('HOSTING_RES', { reqId: msg.reqId, ok: false, status: 0, body: 'Could not reach Sladar.' });
    }
  }

  function mountBoxCanvas() {
    if (state.canvas || !document.body) return;
    const canvas = document.createElement('canvas');
    canvas.id = 'sladar-overlay-boxes';
    document.body.appendChild(canvas);
    state.canvas = canvas;
    state.ctx = canvas.getContext('2d');
    resizeBoxCanvas();
    new ResizeObserver(resizeBoxCanvas).observe(canvas);
    syncRadarDom();
    requestDraw();
    setInterval(() => {
      if (config.source.mode === 'web') pushMenuState(false);
    }, 1000);
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', mountBoxCanvas, { once: true });
  } else {
    mountBoxCanvas();
  }
})();
)sladar_js";
}

// Standalone Dear ImGui-styled menu HTML loaded into the Menu window.
// Every setting changed here applies strictly to the overlay (never browser localStorage).
inline std::string build_imgui_menu_html(std::string_view initial_config_json, std::string_view target_url) {
    const std::string escaped_url = escape_html(target_url);
    std::string safe_json;
    safe_json.reserve(initial_config_json.size());
    for (unsigned char ch : initial_config_json) {
        if (ch == '\\') {
            safe_json += "\\\\";
        } else if (ch == '\'') {
            safe_json += "\\'";
        } else if (ch == '\n' || ch == '\r') {
            continue;
        } else if (ch == '<') {
            safe_json += "\\u003c";
        } else if (ch == '>') {
            safe_json += "\\u003e";
        } else {
            safe_json.push_back(static_cast<char>(ch));
        }
    }

    return R"sladar_html(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Sladar Overlay — ImGui Menu</title>
<style>
  :root {
    color-scheme: dark;
    --bg: #0e1015;
    --win: #14171f;
    --child: #181c26;
    --frame: #1f2533;
    --frame-hover: #283044;
    --border: #2c3447;
    --header: #243859;
    --header-active: #2e4d7a;
    --accent: #4c8bf5;
    --mint: #63edc1;
    --warn: #f0b56b;
    --danger: #ef7379;
    --text: #e6ebf4;
    --muted: #93a0b6;
    font: 12.5px/1.4 system-ui, -apple-system, sans-serif;
  }
  *, *::before, *::after { box-sizing: border-box; }
  html, body {
    margin: 0; height: 100%; overflow: hidden;
    background: var(--bg); color: var(--text);
    user-select: none;
  }
  body { display: flex; flex-direction: column; }

  .im-titlebar {
    display: flex; align-items: center; gap: 8px;
    padding: 6px 10px;
    background: linear-gradient(180deg, #213452, #19273d);
    border-bottom: 1px solid var(--border);
    flex: none;
  }
  .im-title { font-weight: 700; font-size: 13px; letter-spacing: 0.01em; }
  .im-status {
    display: inline-flex; align-items: center; gap: 6px;
    padding: 2px 8px; border-radius: 3px;
    background: rgba(14,16,21,0.55); border: 1px solid var(--border);
    font-size: 11.5px; color: var(--muted);
  }
  .im-dot { width: 7px; height: 7px; border-radius: 50%; background: #7a879c; flex: none; }
  .im-status.is-live .im-dot { background: var(--mint); }
  .im-status.is-demo .im-dot, .im-status.is-stale .im-dot, .im-status.is-degraded .im-dot { background: var(--warn); }
  .im-spacer { flex: 1; }

  .im-btn {
    background: var(--frame); color: var(--text);
    border: 1px solid var(--border); border-radius: 2px;
    padding: 3px 9px; font: inherit; font-weight: 600;
    cursor: pointer; min-height: 24px;
  }
  .im-btn:hover { background: var(--frame-hover); border-color: var(--accent); }
  .im-btn.is-primary { background: var(--header); border-color: var(--accent); }
  .im-btn.is-primary:hover { background: var(--header-active); }
  .im-btn.is-danger:hover { border-color: var(--danger); color: var(--danger); }
  .im-btn:disabled { opacity: 0.55; cursor: default; }

  .im-quickbar {
    display: flex; align-items: center; gap: 8px; flex-wrap: wrap;
    padding: 6px 10px;
    background: var(--win); border-bottom: 1px solid var(--border);
    flex: none;
  }
  .im-quickbar label { display: inline-flex; align-items: center; gap: 5px; font-size: 12px; }
  .im-note-pill {
    font-size: 11px; color: var(--mint);
    background: rgba(99, 237, 193, 0.08);
    border: 1px solid rgba(99, 237, 193, 0.3);
    padding: 2px 7px; border-radius: 2px;
  }
  .im-seg {
    display: inline-flex; border: 1px solid var(--border); border-radius: 2px; overflow: hidden;
  }
  .im-seg-full { display: grid; grid-template-columns: 1fr 1fr; width: 100%; }
  .im-seg-btn {
    background: var(--frame); color: var(--muted);
    border: 0; border-right: 1px solid var(--border);
    padding: 3px 9px; font: inherit; font-weight: 600;
    cursor: pointer; min-height: 24px;
  }
  .im-seg-btn:last-child { border-right: 0; }
  .im-seg-btn:hover { background: var(--frame-hover); color: var(--text); }
  .im-seg-btn.is-active {
    background: var(--header-active); color: #fff;
    box-shadow: inset 0 -2px 0 var(--mint);
  }

  .im-tabs {
    display: flex; gap: 2px; padding: 5px 8px 0;
    background: var(--win); border-bottom: 1px solid var(--border);
    flex: none; overflow-x: auto;
  }
  .im-tab {
    background: var(--frame); color: var(--muted);
    border: 1px solid var(--border); border-bottom: 0;
    border-radius: 3px 3px 0 0;
    padding: 5px 11px; font: inherit; font-weight: 600;
    cursor: pointer; white-space: nowrap;
  }
  .im-tab:hover { color: var(--text); background: var(--frame-hover); }
  .im-tab.is-active {
    background: var(--header-active); color: #fff;
    border-color: var(--accent);
  }

  .im-body {
    flex: 1; min-height: 0; overflow-y: auto;
    padding: 10px; background: var(--bg);
  }
  .im-pane { display: none; flex-direction: column; gap: 8px; }
  .im-pane.is-active { display: flex; }

  .im-section {
    background: var(--child); border: 1px solid var(--border); border-radius: 2px;
  }
  .im-section-hdr {
    display: flex; align-items: center; justify-content: space-between;
    padding: 5px 9px;
    background: var(--header); color: #fff;
    font-weight: 700; font-size: 12px; cursor: pointer;
  }
  .im-section-hdr:hover { background: var(--header-active); }
  .im-section-body { padding: 8px 10px; display: flex; flex-direction: column; gap: 7px; }
  .im-section.is-collapsed .im-section-body { display: none; }

  .im-row {
    display: flex; align-items: center; justify-content: space-between; gap: 8px;
    min-height: 24px;
  }
  .im-check {
    display: inline-flex; align-items: center; gap: 7px; cursor: pointer;
  }
  .im-check input[type="checkbox"] {
    width: 14px; height: 14px; margin: 0; accent-color: var(--accent); cursor: pointer;
  }
  .im-grid-2 { display: grid; grid-template-columns: 1fr 1fr; gap: 6px 12px; }
  .im-hint { color: var(--muted); font-size: 11px; line-height: 1.35; }
  .im-mono { font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-variant-numeric: tabular-nums; }

  input[type="text"], input[type="search"], input[type="password"], input[type="number"], select {
    background: var(--frame); color: var(--text);
    border: 1px solid var(--border); border-radius: 2px;
    padding: 3px 6px; font: inherit; min-height: 24px;
    user-select: text;
  }
  input[type="text"]:focus, input[type="search"]:focus, input[type="password"]:focus,
  input[type="number"]:focus, select:focus {
    outline: none; border-color: var(--accent);
  }
  input[type="range"] { accent-color: var(--accent); cursor: pointer; }

  .im-slider-row {
    display: grid; grid-template-columns: 120px 1fr 104px; align-items: center; gap: 8px;
  }
  .im-slider-val { text-align: right; color: var(--mint); font-size: 11.5px; }

  /* Dear ImGui RGBA Color Picker Widget */
  .cp-wrap {
    display: flex; flex-direction: column; gap: 7px;
    padding: 7px; background: var(--win);
    border: 1px solid var(--border); border-radius: 2px;
  }
  .cp-visual {
    display: grid; grid-template-columns: 1fr 18px 18px; gap: 6px; height: 136px;
  }
  .cp-sv, .cp-hue, .cp-alpha {
    position: relative; border: 1px solid var(--border); cursor: crosshair; overflow: hidden;
  }
  .cp-sv canvas, .cp-hue canvas, .cp-alpha canvas {
    display: block; width: 100%; height: 100%;
  }
  .cp-knob {
    position: absolute; width: 10px; height: 10px;
    border: 2px solid #fff; box-shadow: 0 0 0 1px #000;
    border-radius: 50%; transform: translate(-50%, -50%);
    pointer-events: none;
  }
  .cp-bar-knob {
    position: absolute; left: 0; right: 0; height: 4px;
    border: 1px solid #fff; box-shadow: 0 0 0 1px #000;
    transform: translateY(-50%); pointer-events: none;
  }
  .cp-inputs {
    display: grid; grid-template-columns: 36px repeat(4, minmax(0, 1fr)); gap: 5px; align-items: center;
  }
  .cp-swatch {
    width: 36px; height: 24px; border: 1px solid var(--border); border-radius: 2px;
    background-image: linear-gradient(45deg, #444 25%, transparent 25%),
      linear-gradient(-45deg, #444 25%, transparent 25%),
      linear-gradient(45deg, transparent 75%, #444 75%),
      linear-gradient(-45deg, transparent 75%, #444 75%);
    background-size: 8px 8px; background-position: 0 0, 0 4px, 4px -4px, -4px 0;
    position: relative; overflow: hidden;
  }
  .cp-swatch-fill { position: absolute; inset: 0; }
  .cp-chan {
    display: flex; align-items: center; gap: 3px;
  }
  .cp-chan span { color: var(--muted); font-size: 11px; width: 11px; flex: none; }
  .cp-chan input { width: 100%; min-width: 0; padding: 2px 4px; font-size: 11.5px; }
  .cp-text-row {
    display: grid; grid-template-columns: 62px 1fr; gap: 6px; align-items: center;
  }
  .cp-presets { display: flex; gap: 4px; flex-wrap: wrap; }
  .cp-preset {
    width: 18px; height: 18px; border: 1px solid var(--border); border-radius: 2px;
    cursor: pointer; padding: 0;
  }
  .cp-preset:hover { border-color: #fff; }

  .hp-preview {
    height: 10px; border-radius: 2px; border: 1px solid var(--border);
    background: linear-gradient(90deg, #ff3b3b 0%, #f2d74f 50%, #2ee66b 100%);
  }

  /* Marker colors list */
  .marker-row {
    display: grid; grid-template-columns: 95px 32px repeat(3, 52px) 1fr; gap: 5px; align-items: center;
  }
  .marker-row input[type="color"] {
    width: 32px; height: 24px; padding: 1px; background: var(--frame);
    border: 1px solid var(--border); cursor: pointer;
  }
  .marker-row input[type="number"] { width: 100%; padding: 2px 4px; font-size: 11.5px; }
  .marker-row input[type="text"] { width: 100%; padding: 2px 5px; font-size: 11.5px; }

  /* Players roster & inspector */
  .roster-list {
    list-style: none; margin: 0; padding: 0;
    display: flex; flex-direction: column; gap: 3px;
    max-height: 290px; overflow-y: auto;
  }
  .roster-btn {
    display: grid; grid-template-columns: 10px 1fr auto; gap: 8px; align-items: center;
    width: 100%; text-align: left;
    background: var(--frame); border: 1px solid transparent; border-radius: 2px;
    padding: 5px 8px; color: var(--text); font: inherit; cursor: pointer;
  }
  .roster-btn:hover { background: var(--frame-hover); }
  .roster-btn.is-selected { border-color: var(--mint); background: #1d2b38; }
  .roster-dot { width: 8px; height: 8px; border-radius: 50%; }
  .roster-sub { color: var(--muted); font-size: 11px; display: block; }
  .inspector-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 6px; margin-top: 6px; }
  .inspector-grid dt { color: var(--muted); font-size: 10.5px; }
  .inspector-grid dd { margin: 0; font-size: 12px; overflow-wrap: anywhere; }
  .inspector-wide { grid-column: 1 / -1; }

  .im-footer {
    display: flex; align-items: center; justify-content: space-between; gap: 8px;
    padding: 5px 10px;
    background: var(--win); border-top: 1px solid var(--border);
    font-size: 11px; color: var(--muted); flex: none;
  }
  .url-list { list-style: none; margin: 4px 0; padding: 0; display: flex; flex-direction: column; gap: 3px; }
  .url-list code { color: var(--mint); user-select: text; word-break: break-all; }
</style>
</head>
<body>
  <header class="im-titlebar">
    <span class="im-title">Sladar Overlay</span>
    <span id="status-badge" class="im-status"><span class="im-dot"></span><span id="status-label">Connecting</span></span>
    <span id="fps-label" class="im-mono im-hint"></span>
    <span class="im-spacer"></span>
    <button id="btn-reload" class="im-btn" type="button" title="Reload overlay page">Reload</button>
    <button id="btn-hide" class="im-btn" type="button" title="Hide menu window (overlay stays running)">Hide</button>
    <button id="btn-quit" class="im-btn is-danger" type="button" title="Close overlay">Quit</button>
  </header>

  <div class="im-quickbar">
    <div class="im-seg" role="group" aria-label="Data source">
      <button id="quick-src-web" class="im-seg-btn" type="button" title="Use snapshots from Sladar web server">Web</button>
      <button id="quick-src-mem" class="im-seg-btn" type="button" title="Read CS2 memory directly (low latency)">Direct Memory</button>
    </div>
    <label>Map <select id="map-select"><option value="">Auto</option></select></label>
    <label class="im-check"><input id="quick-boxes" type="checkbox">Enemy boxes</label>
    <span class="im-spacer"></span>
    <span class="im-note-pill">Overlay-only settings</span>
  </div>

  <nav class="im-tabs" role="tablist">
    <button class="im-tab is-active" data-tab="boxes" type="button">Boxes</button>
    <button class="im-tab" data-tab="layers" type="button">Layers</button>
    <button class="im-tab" data-tab="camera" type="button">Camera &amp; Display</button>
    <button class="im-tab" data-tab="colors" type="button">Marker Colors</button>
    <button class="im-tab" data-tab="players" type="button">Players (<span id="tab-player-count">0</span>)</button>
    <button class="im-tab" data-tab="hosting" type="button">Hosting</button>
  </nav>

  <main class="im-body">
    <!-- BOXES TAB -->
    <section id="pane-boxes" class="im-pane is-active">
      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Data Source (Web vs Direct Memory)</span></div>
        <div class="im-section-body">
          <div class="im-seg im-seg-full" role="group" aria-label="Overlay data source">
            <button id="opt-src-web" class="im-seg-btn" type="button">Web (Sladar Server)</button>
            <button id="opt-src-mem" class="im-seg-btn" type="button">Direct Memory (CS2)</button>
          </div>
          <div id="poll-ms-row" class="im-slider-row">
            <span>Direct poll rate</span>
            <input id="opt-poll-ms" type="range" min="2" max="50" step="1" value="4">
            <span id="val-poll-ms" class="im-mono im-slider-val">4 ms</span>
          </div>
          <p id="source-mode-hint" class="im-hint"></p>
        </div>
      </div>

      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Enemy Box View</span></div>
        <div class="im-section-body">
          <label class="im-check"><input id="opt-boxes" type="checkbox">Enable Enemy boxes (disables 2D map)</label>
          <div class="im-slider-row">
            <span>Camera FOV</span>
            <input id="opt-box-fov" type="range" min="60" max="120" step="1" value="90">
            <span id="val-box-fov" class="im-mono im-slider-val">90°</span>
          </div>
          <div class="im-slider-row">
            <span>Box thickness</span>
            <input id="opt-box-width" type="range" min="1" max="4" step="0.5" value="1.5">
            <span id="val-box-width" class="im-mono im-slider-val">1.5 px</span>
          </div>
          <label class="im-check"><input id="opt-box-crosshair" type="checkbox">Show center crosshair</label>
          <p class="im-hint">Perspective boxes use your view angles and estimated player dimensions, not wall visibility.</p>
        </div>
      </div>

      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Box Colour (RGBA)</span></div>
        <div class="im-section-body">
          <div id="picker-box-color"></div>
        </div>
      </div>

      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Nametag (Top of Box) &amp; Name Colour (RGBA)</span></div>
        <div class="im-section-body">
          <div class="im-grid-2">
            <label class="im-check"><input id="opt-box-name" type="checkbox">Show nametag on top</label>
            <label class="im-check"><input id="opt-box-dist" type="checkbox">Show distance (m)</label>
            <label class="im-check"><input id="opt-box-weapon" type="checkbox">Show weapon</label>
          </div>
          <div id="picker-name-color"></div>
        </div>
      </div>

      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Healthbar</span></div>
        <div class="im-section-body">
          <label class="im-check"><input id="opt-box-hp" type="checkbox">Show healthbar</label>
          <label class="im-check"><input id="opt-box-hp-copy" type="checkbox">Copy box colour for healthbar</label>
          <div id="hp-preview-bar" class="hp-preview"></div>
          <p id="hp-mode-hint" class="im-hint">Dynamic health colour: Green (100%) → Yellow (50%) → Red (1%).</p>
        </div>
      </div>
    </section>

    <!-- LAYERS TAB -->
    <section id="pane-layers" class="im-pane">
      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Radar &amp; Overlay Layers</span></div>
        <div class="im-section-body">
          <div class="im-grid-2">
            <label class="im-check"><input id="opt-enemies" type="checkbox">Enemies</label>
            <label class="im-check"><input id="opt-teammates" type="checkbox">Teammates</label>
            <label class="im-check"><input id="opt-cones" type="checkbox">View cones</label>
            <label class="im-check"><input id="opt-names" type="checkbox">Names</label>
            <label class="im-check"><input id="opt-health" type="checkbox">Health</label>
            <label class="im-check"><input id="opt-armor" type="checkbox">Armor</label>
            <label class="im-check"><input id="opt-weapons" type="checkbox">Weapons</label>
            <label class="im-check"><input id="opt-spotted" type="checkbox">Spotted</label>
            <label class="im-check"><input id="opt-grenades" type="checkbox">Grenades</label>
            <label class="im-check"><input id="opt-equipment" type="checkbox">Dropped equipment</label>
            <label class="im-check"><input id="opt-bomb" type="checkbox">C4</label>
          </div>
          <p class="im-hint">View cones show facing direction only, not ray-traced line of sight.</p>
        </div>
      </div>
    </section>

    <!-- CAMERA & DISPLAY TAB -->
    <section id="pane-camera" class="im-pane">
      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Camera</span></div>
        <div class="im-section-body">
          <label class="im-check"><input id="opt-rotate" type="checkbox">Rotate with local player</label>
          <label class="im-check"><input id="opt-follow" type="checkbox">Center on local player</label>
          <div class="im-slider-row">
            <span>Maximum range</span>
            <input id="opt-max-range" type="range" min="0" max="500" step="10" value="0">
            <span id="val-max-range" class="im-mono im-slider-val">Unlimited</span>
          </div>
          <div class="im-slider-row">
            <span>Radar zoom</span>
            <input id="opt-zoom" type="range" min="1" max="4" step="0.1" value="1">
            <span id="val-zoom" class="im-mono im-slider-val">1.0×</span>
          </div>
          <div class="im-row">
            <span class="im-hint">Quick zoom &amp; fit</span>
            <div>
              <button id="btn-zoom-out" class="im-btn" type="button">−</button>
              <button id="btn-zoom-in" class="im-btn" type="button">+</button>
              <button id="btn-zoom-fit" class="im-btn" type="button">Fit Map</button>
            </div>
          </div>
        </div>
      </div>

      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Display</span></div>
        <div class="im-section-body">
          <div class="im-row">
            <span>Roster density</span>
            <select id="opt-density">
              <option value="comfortable">Comfortable</option>
              <option value="compact">Compact</option>
            </select>
          </div>
          <label class="im-check"><input id="opt-high-contrast" type="checkbox">High contrast</label>
          <label class="im-check"><input id="opt-reduce-motion" type="checkbox">Reduce motion</label>
          <label class="im-check"><input id="opt-high-refresh" type="checkbox">Continuous high-refresh rendering</label>
          <label class="im-check"><input id="opt-transparent" type="checkbox">Transparent overlay background</label>
          <p class="im-hint">Overlay defaults to transparent background so unpainted pixels stay clear over the game.</p>
        </div>
      </div>

      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Reset</span></div>
        <div class="im-section-body">
          <button id="btn-reset" class="im-btn is-danger" type="button">Reset overlay settings to defaults</button>
          <p class="im-hint">Resets only the overlay configuration; browser menu settings remain unchanged.</p>
        </div>
      </div>
    </section>

    <!-- MARKER COLORS TAB -->
    <section id="pane-colors" class="im-pane">
      <div class="im-section">
        <div class="im-section-hdr"><span>▼ 2D Radar Marker Colors</span></div>
        <div class="im-section-body">
          <label class="im-check"><input id="opt-comp-colors" type="checkbox">Competitive teammate colors</label>
          <div id="marker-colors-container" style="display:flex;flex-direction:column;gap:6px;"></div>
        </div>
      </div>
    </section>

    <!-- PLAYERS TAB -->
    <section id="pane-players" class="im-pane">
      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Detected Players</span></div>
        <div class="im-section-body">
          <input id="roster-search" type="search" placeholder="Search players or weapons">
          <div class="im-grid-2">
            <select id="roster-team">
              <option value="all">All teams</option>
              <option value="enemy">Enemies</option>
              <option value="team">Teammates</option>
            </select>
            <select id="roster-sort">
              <option value="name">Sort: Name</option>
              <option value="health">Sort: Health</option>
              <option value="team">Sort: Team</option>
            </select>
          </div>
          <ul id="roster-list" class="roster-list"><li class="im-hint">Waiting for players…</li></ul>
        </div>
      </div>

      <div id="inspector-section" class="im-section" hidden>
        <div class="im-section-hdr">
          <span id="detail-name">Selected Player</span>
          <button id="btn-clear-player" class="im-btn" type="button">Clear</button>
        </div>
        <div class="im-section-body">
          <div id="detail-state" class="im-hint"></div>
          <dl class="inspector-grid">
            <div><dt>Team</dt><dd id="detail-team">—</dd></div>
            <div><dt>Health</dt><dd id="detail-health">—</dd></div>
            <div><dt>Armor</dt><dd id="detail-armor">—</dd></div>
            <div><dt>Weapon</dt><dd id="detail-weapon">—</dd></div>
            <div class="inspector-wide"><dt>Position</dt><dd id="detail-pos" class="im-mono">—</dd></div>
          </dl>
        </div>
      </div>
    </section>

    <!-- HOSTING TAB -->
    <section id="pane-hosting" class="im-pane">
      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Local Network Sharing</span></div>
        <div class="im-section-body">
          <label class="im-check"><input id="lan-toggle" type="checkbox">Share on the local network</label>
          <div id="lan-pw-wrap">
            <input id="lan-pw" type="password" maxlength="128" placeholder="Optional password (16-128 chars, blank generates)" style="width:100%;">
          </div>
          <div id="lan-details" hidden>
            <ul id="lan-urls" class="url-list"></ul>
            <p id="lan-gen-wrap" class="im-hint" hidden>Generated password (user <strong>sladar</strong>): <code id="lan-gen" class="im-mono"></code></p>
          </div>
          <p id="lan-status" class="im-hint"></p>
        </div>
      </div>

      <div class="im-section">
        <div class="im-section-hdr"><span>▼ Tailscale Funnel</span></div>
        <div class="im-section-body">
          <div id="funnel-pw-wrap">
            <input id="funnel-pw" type="password" maxlength="128" placeholder="Optional viewer password (blank generates)" style="width:100%;">
          </div>
          <button id="funnel-btn" class="im-btn is-primary" type="button">Start Funnel</button>
          <div id="funnel-details" hidden>
            <ul id="funnel-urls" class="url-list"></ul>
            <p id="funnel-gen-wrap" class="im-hint" hidden>Generated password (user <strong>sladar</strong>): <code id="funnel-gen" class="im-mono"></code></p>
          </div>
          <p id="funnel-status" class="im-hint"></p>
        </div>
      </div>
    </section>
  </main>

  <footer class="im-footer">
    <span id="footer-diag">Target: )sladar_html" +
           escaped_url + R"sladar_html(</span>
    <span>Click-through overlay active</span>
  </footer>

<script>
(() => {
  'use strict';

  const DEFAULT_CONFIG = )sladar_html" +
           std::string{default_overlay_config_json} + R"sladar_html(;

  const MAP_LABELS = {
    demo_mirage: 'Mirage', de_mirage: 'Mirage', de_dust2: 'Dust II', de_anubis: 'Anubis',
    de_inferno: 'Inferno', de_ancient: 'Ancient', de_nuke: 'Nuke', de_cache: 'Cache'
  };
  const COMP_COLORS = ['#5b9aff', '#7ad85e', '#f2d74f', '#ff9c51', '#c78aef'];
  const MARKER_META = [
    ['local', 'Local'], ['team', 'Teammates'], ['enemy', 'Enemies'],
    ['dead', 'Dead players'], ['unknown', 'Unknown team'], ['item', 'Equipment']
  ];
  const COLOR_PRESETS = [
    { r: 239, g: 115, b: 121, a: 255 }, { r: 255, g: 59, b: 59, a: 255 },
    { r: 46, g: 230, b: 107, a: 255 }, { r: 99, g: 237, b: 193, a: 255 },
    { r: 97, g: 199, b: 232, a: 255 }, { r: 242, g: 215, b: 79, a: 255 },
    { r: 255, g: 156, b: 81, a: 255 }, { r: 199, g: 138, b: 239, a: 255 },
    { r: 255, g: 255, b: 255, a: 255 }, { r: 231, g: 240, b: 242, a: 255 }
  ];

  const byId = (id) => document.getElementById(id);

  function clampInt(val, lo, hi, fb) {
    const n = Number(val);
    return Number.isFinite(n) ? Math.max(lo, Math.min(hi, Math.round(n))) : fb;
  }

  function cloneDefaults() {
    return JSON.parse(JSON.stringify(DEFAULT_CONFIG));
  }

  function mergeConfig(raw) {
    const cfg = cloneDefaults();
    if (!raw || typeof raw !== 'object') return cfg;
    if (raw.source && typeof raw.source === 'object') {
      if (raw.source.mode === 'memory' || raw.source.mode === 'web') cfg.source.mode = raw.source.mode;
      if (Number.isFinite(raw.source.pollMs)) cfg.source.pollMs = clampInt(raw.source.pollMs, 2, 50, 4);
    }
    if (raw.radar && typeof raw.radar === 'object') {
      for (const k of Object.keys(cfg.radar)) {
        if (k === 'colors') continue;
        if (typeof cfg.radar[k] === 'boolean' && typeof raw.radar[k] === 'boolean') cfg.radar[k] = raw.radar[k];
      }
      if (Number.isFinite(raw.radar.boxFov)) cfg.radar.boxFov = clampInt(raw.radar.boxFov, 60, 120, 90);
      if (Number.isFinite(raw.radar.zoom)) cfg.radar.zoom = Math.max(1, Math.min(4, Math.round(raw.radar.zoom * 10) / 10));
      if (Number.isFinite(raw.radar.maxRange)) cfg.radar.maxRange = clampInt(raw.radar.maxRange, 0, 500, 0);
      if (raw.radar.density === 'compact' || raw.radar.density === 'comfortable') cfg.radar.density = raw.radar.density;
      if (typeof raw.radar.map === 'string' && /^[a-z0-9_-]{0,128}$/i.test(raw.radar.map)) cfg.radar.map = raw.radar.map;
      if (raw.radar.colors && typeof raw.radar.colors === 'object') {
        for (const ck of Object.keys(cfg.radar.colors)) {
          if (typeof raw.radar.colors[ck] === 'string' && /^#[\da-f]{6}$/i.test(raw.radar.colors[ck])) {
            cfg.radar.colors[ck] = raw.radar.colors[ck].toLowerCase();
          }
        }
      }
    }
    if (raw.box && typeof raw.box === 'object') {
      const sRgba = (s, fb) => ({
        r: clampInt(s?.r, 0, 255, fb.r), g: clampInt(s?.g, 0, 255, fb.g),
        b: clampInt(s?.b, 0, 255, fb.b), a: clampInt(s?.a, 0, 255, fb.a)
      });
      cfg.box.color = sRgba(raw.box.color, cfg.box.color);
      cfg.box.nameColor = sRgba(raw.box.nameColor, cfg.box.nameColor);
      if (typeof raw.box.showName === 'boolean') cfg.box.showName = raw.box.showName;
      if (typeof raw.box.showDistance === 'boolean') cfg.box.showDistance = raw.box.showDistance;
      if (typeof raw.box.showWeapon === 'boolean') cfg.box.showWeapon = raw.box.showWeapon;
      if (typeof raw.box.showHealthbar === 'boolean') cfg.box.showHealthbar = raw.box.showHealthbar;
      if (typeof raw.box.healthbarCopyBox === 'boolean') cfg.box.healthbarCopyBox = raw.box.healthbarCopyBox;
      if (typeof raw.box.showCrosshair === 'boolean') cfg.box.showCrosshair = raw.box.showCrosshair;
      if (Number.isFinite(raw.box.lineWidth)) cfg.box.lineWidth = Math.max(1, Math.min(4, Number(raw.box.lineWidth)));
    }
    return cfg;
  }

  let config = cloneDefaults();
  try {
    config = mergeConfig(JSON.parse(')sladar_html" +
           safe_json + R"sladar_html('));
  } catch (_) {}

  // Bridge Menu -> C++ Host via document.title (coalesced on rAF for smooth slider/color drags).
  let bridgeSeq = 0;
  let configPushRaf = 0;
  function sendToHost(kind, payload) {
    document.title = 'SLADAR_BRIDGE:' + kind + ':' + (++bridgeSeq) + ':' + JSON.stringify(payload);
  }

  function flushConfigNow() {
    if (configPushRaf) {
      cancelAnimationFrame(configPushRaf);
      configPushRaf = 0;
    }
    sendToHost('CONFIG', config);
    updateHealthPreview();
  }

  function pushConfig(immediate = true) {
    if (immediate) {
      flushConfigNow();
      return;
    }
    updateHealthPreview();
    if (!configPushRaf) {
      configPushRaf = requestAnimationFrame(() => {
        configPushRaf = 0;
        sendToHost('CONFIG', config);
      });
    }
  }

  // Color conversion helpers (full 0..255 RGB & RGBA support).
  function rgbToHsv(r, g, b) {
    r /= 255; g /= 255; b /= 255;
    const max = Math.max(r, g, b), min = Math.min(r, g, b), d = max - min;
    let h = 0;
    if (d !== 0) {
      if (max === r) h = ((g - b) / d + (g < b ? 6 : 0)) / 6;
      else if (max === g) h = ((b - r) / d + 2) / 6;
      else h = ((r - g) / d + 4) / 6;
    }
    return { h: h * 360, s: max === 0 ? 0 : d / max, v: max };
  }

  function hsvToRgb(h, s, v) {
    h = ((h % 360) + 360) % 360;
    const c = v * s;
    const x = c * (1 - Math.abs((h / 60) % 2 - 1));
    const m = v - c;
    let r = 0, g = 0, b = 0;
    if (h < 60) { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else { r = c; b = x; }
    return { r: Math.round((r + m) * 255), g: Math.round((g + m) * 255), b: Math.round((b + m) * 255) };
  }

  function hex2(n) { return clampInt(n, 0, 255, 0).toString(16).padStart(2, '0'); }
  function rgbaToHex(c) { return `#${hex2(c.r)}${hex2(c.g)}${hex2(c.b)}${hex2(c.a)}`; }
  function hexToRgb(hex) {
    const m = /^#?([\da-f]{6})$/i.exec(hex.trim());
    if (!m) return null;
    const v = parseInt(m[1], 16);
    return { r: (v >> 16) & 255, g: (v >> 8) & 255, b: v & 255 };
  }

  function parseColorText(text, currentAlpha) {
    const t = text.trim();
    const hex8 = /^#?([\da-f]{8})$/i.exec(t);
    if (hex8) {
      const v = parseInt(hex8[1], 16);
      return { r: (v >>> 24) & 255, g: (v >>> 16) & 255, b: (v >>> 8) & 255, a: v & 255 };
    }
    const hex6 = /^#?([\da-f]{6})$/i.exec(t);
    if (hex6) {
      const v = parseInt(hex6[1], 16);
      return { r: (v >> 16) & 255, g: (v >> 8) & 255, b: v & 255, a: currentAlpha };
    }
    const rgbaM = /^rgba?\(\s*(\d{1,3})\s*,\s*(\d{1,3})\s*,\s*(\d{1,3})(?:\s*,\s*([0-9.]+))?\s*\)$/i.exec(t);
    if (rgbaM) {
      const r = clampInt(rgbaM[1], 0, 255, 0);
      const g = clampInt(rgbaM[2], 0, 255, 0);
      const b = clampInt(rgbaM[3], 0, 255, 0);
      let a = currentAlpha;
      if (rgbaM[4] !== undefined) {
        const av = Number(rgbaM[4]);
        if (Number.isFinite(av)) a = av <= 1 && rgbaM[4].includes('.') ? Math.round(av * 255) : clampInt(av, 0, 255, 255);
      }
      return { r, g, b, a };
    }
    const csv = /^(\d{1,3})\s*,\s*(\d{1,3})\s*,\s*(\d{1,3})(?:\s*,\s*(\d{1,3}))?$/.exec(t);
    if (csv) {
      return {
        r: clampInt(csv[1], 0, 255, 0), g: clampInt(csv[2], 0, 255, 0),
        b: clampInt(csv[3], 0, 255, 0), a: csv[4] !== undefined ? clampInt(csv[4], 0, 255, 255) : currentAlpha
      };
    }
    return null;
  }

  // Build interactive Dear ImGui RGBA color picker (2D SV square + Hue + Alpha + R/G/B/A 0..255 + Hex/RGB text).
  function createRgbaPicker(container, getColor, setColor) {
    container.replaceChildren();
    const wrap = document.createElement('div');
    wrap.className = 'cp-wrap';

    const visual = document.createElement('div');
    visual.className = 'cp-visual';

    const svBox = document.createElement('div'); svBox.className = 'cp-sv';
    const svCanvas = document.createElement('canvas'); svCanvas.width = 220; svCanvas.height = 136;
    const svKnob = document.createElement('div'); svKnob.className = 'cp-knob';
    svBox.append(svCanvas, svKnob);

    const hueBox = document.createElement('div'); hueBox.className = 'cp-hue';
    const hueCanvas = document.createElement('canvas'); hueCanvas.width = 18; hueCanvas.height = 136;
    const hueKnob = document.createElement('div'); hueKnob.className = 'cp-bar-knob';
    hueBox.append(hueCanvas, hueKnob);

    const alphaBox = document.createElement('div'); alphaBox.className = 'cp-alpha';
    const alphaCanvas = document.createElement('canvas'); alphaCanvas.width = 18; alphaCanvas.height = 136;
    const alphaKnob = document.createElement('div'); alphaKnob.className = 'cp-bar-knob';
    alphaBox.append(alphaCanvas, alphaKnob);

    visual.append(svBox, hueBox, alphaBox);

    const inputs = document.createElement('div');
    inputs.className = 'cp-inputs';
    const swatch = document.createElement('div'); swatch.className = 'cp-swatch';
    const swatchFill = document.createElement('div'); swatchFill.className = 'cp-swatch-fill';
    swatch.append(swatchFill);
    inputs.append(swatch);

    const chanInputs = {};
    for (const [k, label] of [['r', 'R'], ['g', 'G'], ['b', 'B'], ['a', 'A']]) {
      const box = document.createElement('label'); box.className = 'cp-chan';
      const sp = document.createElement('span'); sp.textContent = label;
      const inp = document.createElement('input');
      inp.type = 'number'; inp.min = '0'; inp.max = '255'; inp.step = '1'; inp.className = 'im-mono';
      chanInputs[k] = inp;
      box.append(sp, inp);
      inputs.append(box);
    }

    const textRow = document.createElement('div'); textRow.className = 'cp-text-row';
    const textLbl = document.createElement('span'); textLbl.className = 'im-hint'; textLbl.textContent = 'RGB / Hex';
    const textInp = document.createElement('input');
    textInp.type = 'text'; textInp.className = 'im-mono';
    textInp.placeholder = 'rgb(255,0,0) or #rrggbbaa';
    textRow.append(textLbl, textInp);

    const presets = document.createElement('div'); presets.className = 'cp-presets';
    for (const p of COLOR_PRESETS) {
      const btn = document.createElement('button');
      btn.type = 'button'; btn.className = 'cp-preset';
      btn.style.background = `rgb(${p.r},${p.g},${p.b})`;
      btn.title = `rgb(${p.r}, ${p.g}, ${p.b})`;
      btn.addEventListener('click', () => {
        const cur = getColor();
        const next = { r: p.r, g: p.g, b: p.b, a: cur.a };
        hsv = rgbToHsv(next.r, next.g, next.b);
        setColor(next);
        renderPicker(true);
      });
      presets.append(btn);
    }

    wrap.append(visual, inputs, textRow, presets);
    container.append(wrap);

    // Paint static Hue bar once.
    const hCtx = hueCanvas.getContext('2d');
    const hGrad = hCtx.createLinearGradient(0, 0, 0, hueCanvas.height);
    hGrad.addColorStop(0.00, '#ff0000'); hGrad.addColorStop(0.17, '#ffff00');
    hGrad.addColorStop(0.33, '#00ff00'); hGrad.addColorStop(0.50, '#00ffff');
    hGrad.addColorStop(0.67, '#0000ff'); hGrad.addColorStop(0.83, '#ff00ff');
    hGrad.addColorStop(1.00, '#ff0000');
    hCtx.fillStyle = hGrad; hCtx.fillRect(0, 0, hueCanvas.width, hueCanvas.height);

    let hsv = rgbToHsv(getColor().r, getColor().g, getColor().b);

    function renderPicker(updateText = true) {
      const c = getColor();
      const svCtx = svCanvas.getContext('2d');
      const base = hsvToRgb(hsv.h, 1, 1);
      svCtx.fillStyle = `rgb(${base.r},${base.g},${base.b})`;
      svCtx.fillRect(0, 0, svCanvas.width, svCanvas.height);
      const wGrad = svCtx.createLinearGradient(0, 0, svCanvas.width, 0);
      wGrad.addColorStop(0, 'rgba(255,255,255,1)'); wGrad.addColorStop(1, 'rgba(255,255,255,0)');
      svCtx.fillStyle = wGrad; svCtx.fillRect(0, 0, svCanvas.width, svCanvas.height);
      const bGrad = svCtx.createLinearGradient(0, 0, 0, svCanvas.height);
      bGrad.addColorStop(0, 'rgba(0,0,0,0)'); bGrad.addColorStop(1, 'rgba(0,0,0,1)');
      svCtx.fillStyle = bGrad; svCtx.fillRect(0, 0, svCanvas.width, svCanvas.height);

      svKnob.style.left = `${(hsv.s * 100).toFixed(2)}%`;
      svKnob.style.top = `${((1 - hsv.v) * 100).toFixed(2)}%`;
      hueKnob.style.top = `${((hsv.h / 360) * 100).toFixed(2)}%`;

      const aCtx = alphaCanvas.getContext('2d');
      for (let y = 0; y < alphaCanvas.height; y += 6) {
        for (let x = 0; x < alphaCanvas.width; x += 6) {
          aCtx.fillStyle = ((x / 6 + y / 6) % 2 === 0) ? '#555' : '#2a2a2a';
          aCtx.fillRect(x, y, 6, 6);
        }
      }
      const aGrad = aCtx.createLinearGradient(0, 0, 0, alphaCanvas.height);
      aGrad.addColorStop(0, `rgba(${c.r},${c.g},${c.b},1)`);
      aGrad.addColorStop(1, `rgba(${c.r},${c.g},${c.b},0)`);
      aCtx.fillStyle = aGrad; aCtx.fillRect(0, 0, alphaCanvas.width, alphaCanvas.height);
      alphaKnob.style.top = `${((1 - c.a / 255) * 100).toFixed(2)}%`;

      swatchFill.style.background = `rgba(${c.r},${c.g},${c.b},${(c.a / 255).toFixed(3)})`;
      for (const k of ['r', 'g', 'b', 'a']) {
        if (document.activeElement !== chanInputs[k]) chanInputs[k].value = String(c[k]);
      }
      if (updateText && document.activeElement !== textInp) {
        textInp.value = `rgba(${c.r}, ${c.g}, ${c.b}, ${(c.a / 255).toFixed(2)})  ${rgbaToHex(c)}`;
      }
    }

    function bindDrag(el, onMove) {
      el.addEventListener('pointerdown', (ev) => {
        if (ev.button !== 0) return;
        el.setPointerCapture(ev.pointerId);
        const apply = (e) => {
          const rect = el.getBoundingClientRect();
          const nx = Math.max(0, Math.min(1, (e.clientX - rect.left) / Math.max(1, rect.width)));
          const ny = Math.max(0, Math.min(1, (e.clientY - rect.top) / Math.max(1, rect.height)));
          onMove(nx, ny);
        };
        apply(ev);
        const move = (e) => apply(e);
        const up = () => {
          el.removeEventListener('pointermove', move);
          el.removeEventListener('pointerup', up);
          el.removeEventListener('pointercancel', up);
        };
        el.addEventListener('pointermove', move);
        el.addEventListener('pointerup', up);
        el.addEventListener('pointercancel', up);
      });
    }

    bindDrag(svBox, (nx, ny) => {
      hsv.s = nx; hsv.v = 1 - ny;
      const rgb = hsvToRgb(hsv.h, hsv.s, hsv.v);
      setColor({ ...rgb, a: getColor().a });
      renderPicker(true);
    });
    bindDrag(hueBox, (_nx, ny) => {
      hsv.h = ny * 359.99;
      const rgb = hsvToRgb(hsv.h, hsv.s, hsv.v);
      setColor({ ...rgb, a: getColor().a });
      renderPicker(true);
    });
    bindDrag(alphaBox, (_nx, ny) => {
      const c = getColor();
      setColor({ r: c.r, g: c.g, b: c.b, a: Math.round((1 - ny) * 255) });
      renderPicker(true);
    });

    for (const k of ['r', 'g', 'b', 'a']) {
      chanInputs[k].addEventListener('input', () => {
        const raw = Number(chanInputs[k].value);
        if (!Number.isFinite(raw)) return;
        const c = { ...getColor(), [k]: clampInt(raw, 0, 255, getColor()[k]) };
        if (k !== 'a') hsv = rgbToHsv(c.r, c.g, c.b);
        setColor(c);
        renderPicker(true);
      });
      chanInputs[k].addEventListener('blur', () => renderPicker(true));
    }

    textInp.addEventListener('change', () => {
      const parsed = parseColorText(textInp.value, getColor().a);
      if (parsed) {
        hsv = rgbToHsv(parsed.r, parsed.g, parsed.b);
        setColor(parsed);
      }
      renderPicker(true);
    });

    renderPicker(true);
    return {
      refresh() {
        const c = getColor();
        hsv = rgbToHsv(c.r, c.g, c.b);
        renderPicker(true);
      }
    };
  }

  const boxColorPicker = createRgbaPicker(byId('picker-box-color'), () => config.box.color, (c) => {
    config.box.color = c;
    pushConfig(false);
  });
  const nameColorPicker = createRgbaPicker(byId('picker-name-color'), () => config.box.nameColor, (c) => {
    config.box.nameColor = c;
    pushConfig(false);
  });

  function updateHealthPreview() {
    const bar = byId('hp-preview-bar');
    const hint = byId('hp-mode-hint');
    if (config.box.healthbarCopyBox) {
      const c = config.box.color;
      bar.style.background = `rgba(${c.r},${c.g},${c.b},${(c.a / 255).toFixed(3)})`;
      hint.textContent = 'Copying Box Colour (RGBA) for the enemy healthbar.';
    } else {
      bar.style.background = 'linear-gradient(90deg, #ff3b3b 0%, #f2d74f 50%, #2ee66b 100%)';
      hint.textContent = 'Dynamic health colour: Green (100%) → Yellow (50%) → Red (1%).';
    }
  }

  // Build 2D radar marker color controls with swatch + RGB 0..255 + Hex input.
  const markerWidgets = {};
  const markerContainer = byId('marker-colors-container');
  for (const [key, title] of MARKER_META) {
    const row = document.createElement('div'); row.className = 'marker-row';
    const lbl = document.createElement('span'); lbl.textContent = title;
    const sw = document.createElement('input'); sw.type = 'color';
    const ri = document.createElement('input'); ri.type = 'number'; ri.min = '0'; ri.max = '255'; ri.className = 'im-mono'; ri.title = 'Red (0-255)';
    const gi = document.createElement('input'); gi.type = 'number'; gi.min = '0'; gi.max = '255'; gi.className = 'im-mono'; gi.title = 'Green (0-255)';
    const bi = document.createElement('input'); bi.type = 'number'; bi.min = '0'; bi.max = '255'; bi.className = 'im-mono'; bi.title = 'Blue (0-255)';
    const hi = document.createElement('input'); hi.type = 'text'; hi.className = 'im-mono'; hi.maxLength = 7;

    function syncRow() {
      const hex = config.radar.colors[key];
      const rgb = hexToRgb(hex) || { r: 255, g: 255, b: 255 };
      sw.value = hex;
      if (document.activeElement !== ri) ri.value = String(rgb.r);
      if (document.activeElement !== gi) gi.value = String(rgb.g);
      if (document.activeElement !== bi) bi.value = String(rgb.b);
      if (document.activeElement !== hi) hi.value = hex;
    }

    sw.addEventListener('input', () => { config.radar.colors[key] = sw.value.toLowerCase(); syncRow(); pushConfig(); });
    const onRgb = () => {
      const r = clampInt(ri.value, 0, 255, 0), g = clampInt(gi.value, 0, 255, 0), b = clampInt(bi.value, 0, 255, 0);
      config.radar.colors[key] = `#${hex2(r)}${hex2(g)}${hex2(b)}`;
      syncRow(); pushConfig();
    };
    ri.addEventListener('input', onRgb); gi.addEventListener('input', onRgb); bi.addEventListener('input', onRgb);
    hi.addEventListener('change', () => {
      const rgb = hexToRgb(hi.value);
      if (rgb) { config.radar.colors[key] = `#${hex2(rgb.r)}${hex2(rgb.g)}${hex2(rgb.b)}`; pushConfig(); }
      syncRow();
    });
    row.append(lbl, sw, ri, gi, bi, hi);
    markerContainer.append(row);
    markerWidgets[key] = { syncRow };
  }

  // Tabs & collapsible ImGui headers.
  for (const tab of document.querySelectorAll('.im-tab')) {
    tab.addEventListener('click', () => {
      document.querySelectorAll('.im-tab').forEach((t) => t.classList.toggle('is-active', t === tab));
      document.querySelectorAll('.im-pane').forEach((p) => p.classList.toggle('is-active', p.id === `pane-${tab.dataset.tab}`));
      if (tab.dataset.tab === 'players') {
        renderRoster(true);
      } else if (tab.dataset.tab === 'hosting') {
        void refreshHosting('lan');
        void refreshHosting('funnel');
      }
    });
  }
  for (const hdr of document.querySelectorAll('.im-section-hdr')) {
    hdr.addEventListener('click', (ev) => {
      if (ev.target.tagName === 'BUTTON') return;
      const sec = hdr.parentElement;
      sec.classList.toggle('is-collapsed');
      const sp = hdr.querySelector('span');
      if (sp && (sp.textContent.startsWith('▼ ') || sp.textContent.startsWith('▶ '))) {
        sp.textContent = (sec.classList.contains('is-collapsed') ? '▶ ' : '▼ ') + sp.textContent.slice(2);
      }
    });
  }

  // Bind standard radar checkboxes & box controls.
  const radarChecks = [
    ['opt-boxes', 'boxes'], ['quick-boxes', 'boxes'], ['opt-enemies', 'enemies'], ['opt-teammates', 'teammates'],
    ['opt-cones', 'cones'], ['opt-names', 'names'], ['opt-health', 'health'], ['opt-armor', 'armor'],
    ['opt-weapons', 'weapons'], ['opt-spotted', 'spotted'], ['opt-grenades', 'grenades'],
    ['opt-equipment', 'equipment'], ['opt-bomb', 'bomb'], ['opt-rotate', 'rotate'], ['opt-follow', 'follow'],
    ['opt-high-contrast', 'highContrast'], ['opt-reduce-motion', 'reduceMotion'],
    ['opt-high-refresh', 'highRefresh'], ['opt-transparent', 'transparentBackground'],
    ['opt-comp-colors', 'competitiveColors']
  ];
  const boxChecks = [
    ['opt-box-name', 'showName'], ['opt-box-dist', 'showDistance'], ['opt-box-weapon', 'showWeapon'],
    ['opt-box-hp', 'showHealthbar'], ['opt-box-hp-copy', 'healthbarCopyBox'], ['opt-box-crosshair', 'showCrosshair']
  ];

  function renderSourceControls() {
    const isMem = config.source.mode === 'memory';
    for (const id of ['quick-src-web', 'opt-src-web']) byId(id).classList.toggle('is-active', !isMem);
    for (const id of ['quick-src-mem', 'opt-src-mem']) byId(id).classList.toggle('is-active', isMem);
    byId('opt-poll-ms').value = String(config.source.pollMs);
    const approxHz = Math.round(1000 / Math.max(1, config.source.pollMs));
    byId('val-poll-ms').textContent = `${config.source.pollMs} ms (~${approxHz} Hz)`;
    byId('poll-ms-row').style.opacity = isMem ? '1' : '0.55';
    byId('source-mode-hint').textContent = isMem
      ? 'Reading CS2 directly via Sladar\u2019s read-only collector (process_vm_readv + schema resolver) and drawing enemy boxes natively with Cairo for minimal camera lag.'
      : 'Receiving snapshots from Sladar\u2019s HTTP/SSE web stream (supports --demo, LAN/Funnel sharing, and GSI map detection).';
  }

  function setDataSource(mode) {
    if (mode !== 'web' && mode !== 'memory') return;
    if (config.source.mode === mode) return;
    config.source.mode = mode;
    renderSourceControls();
    pushConfig();
  }

  function renderControlsFromConfig() {
    renderSourceControls();
    for (const [id, key] of radarChecks) byId(id).checked = Boolean(config.radar[key]);
    for (const [id, key] of boxChecks) byId(id).checked = Boolean(config.box[key]);
    byId('opt-box-fov').value = String(config.radar.boxFov);
    byId('val-box-fov').textContent = `${config.radar.boxFov}°`;
    byId('opt-box-width').value = String(config.box.lineWidth);
    byId('val-box-width').textContent = `${config.box.lineWidth.toFixed(1)} px`;
    byId('opt-max-range').value = String(config.radar.maxRange);
    byId('val-max-range').textContent = config.radar.maxRange ? `${config.radar.maxRange} m` : 'Unlimited';
    byId('opt-zoom').value = String(config.radar.zoom);
    byId('val-zoom').textContent = `${config.radar.zoom.toFixed(1)}×`;
    byId('opt-density').value = config.radar.density;
    byId('map-select').value = config.radar.map;
    byId('map-select').disabled = lastState.source === 'demo' || config.radar.boxes;
    for (const w of Object.values(markerWidgets)) w.syncRow();
    boxColorPicker.refresh();
    nameColorPicker.refresh();
    updateHealthPreview();
  }

  byId('quick-src-web').addEventListener('click', () => setDataSource('web'));
  byId('quick-src-mem').addEventListener('click', () => setDataSource('memory'));
  byId('opt-src-web').addEventListener('click', () => setDataSource('web'));
  byId('opt-src-mem').addEventListener('click', () => setDataSource('memory'));
  byId('opt-poll-ms').addEventListener('input', () => {
    config.source.pollMs = clampInt(byId('opt-poll-ms').value, 2, 50, 4);
    renderSourceControls();
    pushConfig(false);
  });

  for (const [id, key] of radarChecks) {
    byId(id).addEventListener('change', () => {
      config.radar[key] = byId(id).checked;
      if (key === 'boxes') {
        byId('opt-boxes').checked = config.radar.boxes;
        byId('quick-boxes').checked = config.radar.boxes;
        byId('map-select').disabled = lastState.source === 'demo' || config.radar.boxes;
      }
      pushConfig();
      renderRoster();
    });
  }
  for (const [id, key] of boxChecks) {
    byId(id).addEventListener('change', () => {
      config.box[key] = byId(id).checked;
      pushConfig();
    });
  }
  byId('opt-box-fov').addEventListener('input', () => {
    config.radar.boxFov = clampInt(byId('opt-box-fov').value, 60, 120, 90);
    byId('val-box-fov').textContent = `${config.radar.boxFov}°`;
    pushConfig(false);
  });
  byId('opt-box-width').addEventListener('input', () => {
    config.box.lineWidth = Math.max(1, Math.min(4, Number(byId('opt-box-width').value) || 1.5));
    byId('val-box-width').textContent = `${config.box.lineWidth.toFixed(1)} px`;
    pushConfig(false);
  });
  byId('opt-max-range').addEventListener('input', () => {
    config.radar.maxRange = clampInt(byId('opt-max-range').value, 0, 500, 0);
    byId('val-max-range').textContent = config.radar.maxRange ? `${config.radar.maxRange} m` : 'Unlimited';
    pushConfig(false);
  });
  const setZoom = (z) => {
    config.radar.zoom = Math.max(1, Math.min(4, Math.round(z * 10) / 10));
    byId('opt-zoom').value = String(config.radar.zoom);
    byId('val-zoom').textContent = `${config.radar.zoom.toFixed(1)}×`;
    pushConfig();
  };
  byId('opt-zoom').addEventListener('input', () => setZoom(Number(byId('opt-zoom').value)));
  byId('btn-zoom-in').addEventListener('click', () => setZoom(config.radar.zoom + 0.1));
  byId('btn-zoom-out').addEventListener('click', () => setZoom(config.radar.zoom - 0.1));
  byId('btn-zoom-fit').addEventListener('click', () => {
    config.radar.zoom = 1; config.radar.follow = false; config.radar.rotate = false;
    renderControlsFromConfig();
    pushConfig();
    sendToHost('ACTION', { type: 'fit' });
  });
  byId('opt-density').addEventListener('change', () => {
    config.radar.density = byId('opt-density').value === 'compact' ? 'compact' : 'comfortable';
    pushConfig();
  });
  byId('map-select').addEventListener('change', () => {
    config.radar.map = byId('map-select').value;
    pushConfig();
  });
  byId('btn-reset').addEventListener('click', () => {
    config = cloneDefaults();
    renderControlsFromConfig();
    pushConfig();
  });
  byId('btn-reload').addEventListener('click', () => sendToHost('HOST_CMD', { cmd: 'reload' }));
  byId('btn-hide').addEventListener('click', () => sendToHost('HOST_CMD', { cmd: 'hide-menu' }));
  byId('btn-quit').addEventListener('click', () => sendToHost('HOST_CMD', { cmd: 'quit' }));

  // Live state, map options, players roster & inspector.
  let lastState = {
    feed: 'offline', label: 'Connecting', source: '', diagnostic: '', boxNote: '',
    map: '', mapReport: null, mapKeys: [], fpsHz: 0, localTeam: null, selectedId: null, players: []
  };
  let lastMapSig = '';
  let lastRosterSig = '';

  function mapLabel(k) { return Object.hasOwn(MAP_LABELS, k) ? MAP_LABELS[k] : k; }

  function affiliation(p) {
    if (p.local) return 'local';
    const lt = lastState.localTeam;
    if ((lt !== 2 && lt !== 3) || (p.team !== 2 && p.team !== 3)) return 'unknown';
    return p.team === lt ? 'team' : 'enemy';
  }

  function playerColor(p) {
    const c = config.radar.colors;
    if (!p.alive) return c.dead;
    const rel = affiliation(p);
    if (rel === 'team' && config.radar.competitiveColors && Number.isInteger(p.competitiveColor)) {
      return COMP_COLORS[p.competitiveColor] ?? c.team;
    }
    return c[rel];
  }

  function refreshMaps() {
    const detected = (lastState.mapReport && lastState.mapReport.startsWith('map '))
      ? lastState.mapReport.slice(4) : (lastState.map || '');
    const keys = [...lastState.mapKeys];
    if (config.radar.map && !keys.includes(config.radar.map)) keys.push(config.radar.map);
    if (lastState.source === 'demo' && !keys.includes('de_mirage')) keys.push('de_mirage');
    keys.sort((a, b) => mapLabel(a).localeCompare(mapLabel(b)));
    const sig = JSON.stringify([detected, keys, lastState.source, config.radar.boxes, config.radar.map]);
    if (sig === lastMapSig) return;
    lastMapSig = sig;
    const sel = byId('map-select');
    const autoText = detected ? `Auto · ${mapLabel(detected)}` : 'Auto';
    sel.replaceChildren(new Option(autoText, ''), ...keys.map((k) => new Option(mapLabel(k), k)));
    sel.value = lastState.source === 'demo' ? 'de_mirage' : config.radar.map;
    sel.disabled = lastState.source === 'demo' || config.radar.boxes;
  }

  function renderInspector() {
    const sec = byId('inspector-section');
    const p = lastState.selectedId === null ? null : lastState.players.find((e) => e.id === lastState.selectedId);
    sec.hidden = !p;
    if (!p) return;
    const rel = affiliation(p);
    const team = p.team === 2 ? 'T' : p.team === 3 ? 'CT' : 'Unknown';
    const relTxt = rel === 'unknown' ? team : `${{ local: 'Local', team: 'Teammate', enemy: 'Enemy' }[rel]} · ${team}`;
    const spotted = p.spotted == null ? 'Spotted unavailable' : p.spotted ? 'Engine reports spotted' : 'Not spotted';
    byId('detail-name').textContent = p.name || `Player ${p.id}`;
    byId('detail-state').textContent = `${p.alive ? 'Alive' : 'Dead'} · ${spotted}${p.local ? ' · Local player' : ''}`;
    byId('detail-team').textContent = relTxt;
    byId('detail-health').textContent = String(p.health);
    byId('detail-armor').textContent = p.armor == null ? '—' : String(p.armor);
    byId('detail-weapon').textContent = p.weapon || '—';
    const pos = p.position || { x: 0, y: 0, z: 0 };
    byId('detail-pos').textContent = `X ${Number(pos.x).toFixed(1)} · Y ${Number(pos.y).toFixed(1)} · Z ${Number(pos.z).toFixed(1)}`;
  }

  function renderRoster(force = false) {
    if (!force && !byId('pane-players').classList.contains('is-active')) return;
    const q = byId('roster-search').value.trim().toLowerCase();
    const tf = byId('roster-team').value;
    const sort = byId('roster-sort').value;
    const players = lastState.players.filter((p) => {
      const rel = affiliation(p);
      if (tf === 'enemy' && rel !== 'enemy') return false;
      if (tf === 'team' && rel !== 'team' && rel !== 'local') return false;
      return !q || `${p.name || ''} ${p.weapon || ''}`.toLowerCase().includes(q);
    });
    players.sort((a, b) => {
      if (sort === 'health') return b.health - a.health || (a.name || '').localeCompare(b.name || '');
      if (sort === 'team') return a.team - b.team || (a.name || '').localeCompare(b.name || '');
      return (a.name || '').localeCompare(b.name || '');
    });
    const sig = JSON.stringify([lastState.selectedId, lastState.localTeam, players.map((p) =>
      [p.id, p.name, p.team, p.alive, p.health, p.weapon, p.spotted, playerColor(p)])]);
    if (force || sig !== lastRosterSig) {
      lastRosterSig = sig;
      const list = byId('roster-list');
      const frag = document.createDocumentFragment();
      if (!players.length) {
        const li = document.createElement('li'); li.className = 'im-hint';
        li.textContent = lastState.players.length ? 'No players match filters.' : 'No player data received.';
        frag.append(li);
      }
      for (const p of players) {
        const li = document.createElement('li');
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'roster-btn' + (p.id === lastState.selectedId ? ' is-selected' : '');
        const dot = document.createElement('span'); dot.className = 'roster-dot';
        dot.style.background = playerColor(p);
        const mid = document.createElement('span');
        const nm = document.createElement('span'); nm.textContent = p.name || `Player ${p.id}`;
        const sub = document.createElement('span'); sub.className = 'roster-sub';
        sub.textContent = `${p.weapon || 'Unknown weapon'}${p.spotted ? ' · spotted' : ''}`;
        mid.append(nm, sub);
        const hp = document.createElement('span'); hp.className = 'im-mono';
        hp.textContent = p.alive ? `${p.health} HP` : 'DEAD';
        btn.append(dot, mid, hp);
        btn.addEventListener('click', () => {
          lastState.selectedId = p.id;
          sendToHost('ACTION', { type: 'select-player', id: p.id });
          renderRoster(true); renderInspector();
        });
        li.append(btn); frag.append(li);
      }
      list.replaceChildren(frag);
    }
    renderInspector();
  }

  byId('roster-search').addEventListener('input', () => renderRoster(true));
  byId('roster-team').addEventListener('change', () => renderRoster(true));
  byId('roster-sort').addEventListener('change', () => renderRoster(true));
  byId('btn-clear-player').addEventListener('click', () => {
    lastState.selectedId = null;
    sendToHost('ACTION', { type: 'select-player', id: null });
    renderRoster(true); renderInspector();
  });

  // Hosting proxy (routed through overlay_view's real http://127.0.0.1:PORT origin).
  let hostingReqSeq = 0;
  const hostingWaiters = new Map();
  const hostingState = { lan: null, funnel: null };

  function hostingRequest(endpoint, payload) {
    return new Promise((resolve, reject) => {
      const reqId = ++hostingReqSeq;
      const timer = setTimeout(() => {
        hostingWaiters.delete(reqId);
        reject(new Error('Hosting request timed out.'));
      }, 6000);
      hostingWaiters.set(reqId, { resolve, reject, timer });
      sendToHost('ACTION', { type: 'hosting-req', reqId, endpoint, payload });
    });
  }

  window.__sladarMenuHostingRes = (res) => {
    const waiter = hostingWaiters.get(res?.reqId);
    if (!waiter) return;
    clearTimeout(waiter.timer);
    hostingWaiters.delete(res.reqId);
    if (!res.ok) waiter.reject(new Error(res.body || 'Request failed.'));
    else {
      try { waiter.resolve(JSON.parse(res.body)); } catch (_) { waiter.reject(new Error('Invalid response.')); }
    }
  };

  function renderHosting(kind, msg = '') {
    const st = hostingState[kind];
    if (kind === 'lan') {
      const active = Boolean(st?.enabled);
      byId('lan-toggle').checked = active;
      byId('lan-pw-wrap').hidden = active;
      byId('lan-details').hidden = !active;
      const list = byId('lan-urls');
      list.replaceChildren(...(st?.urls || []).map((u) => {
        const li = document.createElement('li'); const code = document.createElement('code'); code.textContent = u;
        li.append(code); return li;
      }));
      byId('lan-gen-wrap').hidden = !st?.generatedPassword;
      byId('lan-gen').textContent = st?.generatedPassword || '';
      byId('lan-status').textContent = msg || st?.error || '';
    } else {
      const avail = !st || st.available !== false;
      const active = Boolean(st?.enabled || st?.starting);
      byId('funnel-btn').disabled = !avail;
      byId('funnel-btn').textContent = active ? 'Stop Funnel' : 'Start Funnel';
      byId('funnel-pw-wrap').hidden = !avail || active;
      byId('funnel-details').hidden = !st?.enabled;
      const list = byId('funnel-urls');
      list.replaceChildren(...(st?.urls || []).map((u) => {
        const li = document.createElement('li'); const code = document.createElement('code'); code.textContent = u;
        li.append(code); return li;
      }));
      byId('funnel-gen-wrap').hidden = !st?.generatedPassword;
      byId('funnel-gen').textContent = st?.generatedPassword || '';
      byId('funnel-status').textContent = msg || st?.error || (st?.starting ? 'Starting Tailscale Funnel…' : '');
    }
  }

  let funnelPollTimer = 0;
  async function refreshHosting(kind) {
    if (kind === 'funnel') clearTimeout(funnelPollTimer);
    try {
      hostingState[kind] = await hostingRequest(kind === 'lan' ? '/api/lan' : '/api/funnel');
      renderHosting(kind);
      if (kind === 'funnel' && hostingState.funnel?.starting && byId('pane-hosting').classList.contains('is-active')) {
        funnelPollTimer = setTimeout(() => void refreshHosting('funnel'), 500);
      }
    } catch (err) {
      renderHosting(kind, err.message);
    }
  }

  byId('lan-toggle').addEventListener('change', async () => {
    const enable = byId('lan-toggle').checked;
    byId('lan-toggle').disabled = true;
    renderHosting('lan', enable ? 'Starting LAN sharing…' : 'Stopping LAN sharing…');
    try {
      hostingState.lan = await hostingRequest('/api/lan', {
        action: enable ? 'enable' : 'disable',
        password: enable ? byId('lan-pw').value : ''
      });
      byId('lan-pw').value = '';
      renderHosting('lan');
    } catch (err) {
      renderHosting('lan', err.message);
      await refreshHosting('lan');
    } finally {
      byId('lan-toggle').disabled = false;
    }
  });

  byId('funnel-btn').addEventListener('click', async () => {
    const active = Boolean(hostingState.funnel?.enabled || hostingState.funnel?.starting);
    const enable = !active;
    byId('funnel-btn').disabled = true;
    renderHosting('funnel', enable ? 'Starting Tailscale Funnel…' : 'Stopping Tailscale Funnel…');
    try {
      hostingState.funnel = await hostingRequest('/api/funnel', {
        action: enable ? 'enable' : 'disable',
        password: enable ? byId('funnel-pw').value : ''
      });
      byId('funnel-pw').value = '';
      renderHosting('funnel');
    } catch (err) {
      renderHosting('funnel', err.message);
      await refreshHosting('funnel');
    } finally {
      byId('funnel-btn').disabled = false;
    }
  });

  window.__sladarMenuState = (next) => {
    if (!next || typeof next !== 'object') return;
    const expected = config.source.mode;
    if (next.dataSource && next.dataSource !== expected) return;
    if (next.dataSource === 'memory' && (!next.mapKeys || !next.mapKeys.length) && lastState.mapKeys?.length) {
      next = { ...next, mapKeys: lastState.mapKeys };
    }
    lastState = next;
    const badge = byId('status-badge');
    badge.className = `im-status is-${next.feed || 'offline'}`;
    byId('status-label').textContent = next.label || 'Connecting';
    byId('fps-label').textContent = next.fpsHz ? `${next.fpsHz} Hz` : '';
    byId('tab-player-count').textContent = String((next.players || []).length);
    const diag = [next.diagnostic, next.boxNote].filter(Boolean).join(' · ');
    byId('footer-diag').textContent = diag || 'Overlay-only settings active';
    refreshMaps();
    renderRoster();
  };

  renderControlsFromConfig();
  pushConfig();
  sendToHost('ACTION', { type: 'ping' });
})();
</script>
</body>
</html>)sladar_html";
}

inline std::string build_waiting_html(std::string_view url, std::string_view detail) {
    const std::string escaped_url = escape_html(url);
    const std::string escaped_detail = escape_html(detail);
    return R"sladar_html(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<style>
  html, body {
    margin: 0; width: 100%; height: 100%; overflow: hidden;
    background: transparent !important; font: 12px/1.4 system-ui, sans-serif;
  }
  .wait-pill {
    position: fixed; right: 18px; bottom: 18px;
    display: inline-flex; align-items: center; gap: 8px;
    max-width: min(56ch, calc(100vw - 36px));
    padding: 7px 12px; border-radius: 8px;
    border: 1px solid #2e343f; background: rgba(23, 26, 32, 0.92);
    color: #eef1f6; pointer-events: none; overflow-wrap: anywhere;
  }
  .wait-dot { width: 7px; height: 7px; border-radius: 50%; background: #f0b56b; flex: none; }
  .wait-detail { color: #a3acba; }
</style>
</head>
<body>
  <div class="wait-pill" role="status">
    <span class="wait-dot"></span>
    <span>Waiting for Sladar at )sladar_html" +
           escaped_url + R"sladar_html(<span class="wait-detail"> · )sladar_html" + escaped_detail +
           R"sladar_html(</span></span>
  </div>
</body>
</html>)sladar_html";
}

}  // namespace sladar::overlay
