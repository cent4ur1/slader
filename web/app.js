(() => {
  'use strict';

  const SETTINGS_KEY = 'sladar.settings.v1';
  const STALE_AFTER_MS = 3000;
  const mapSourceNotes = {
    disabled: 'Set up GSI and start Sladar with --gsi-token-file to use Auto.',
    waiting: 'Waiting for a CS2 map report. Check the GSI config and token.',
    menu: 'CS2 has no active map.',
    expired: 'CS2 map reports stopped.'
  };
  const byId = (id) => document.getElementById(id);
  const defaultColors = Object.freeze({
    local: '#63edc1', team: '#61c7e8', enemy: '#ef7379', dead: '#73838a', unknown: '#b5c2cc', item: '#f0b56b'
  });
  // CS2's Competitive_TeamColor_0 through Competitive_TeamColor_4 order.
  const competitiveColors = ['#5b9aff', '#7ad85e', '#f2d74f', '#ff9c51', '#c78aef'];
  const grenadeMarkers = {
    smoke: { color: '#c0c7cc', glyph: 'S', label: 'Smoke grenade' },
    flashbang: { color: '#fff1ae', glyph: 'F', label: 'Flashbang' },
    he: { color: '#ff8585', glyph: 'HE', label: 'HE grenade' },
    molotov: { color: '#ffb265', glyph: 'M', label: 'Molotov' },
    incendiary: { color: '#ff9678', glyph: 'I', label: 'Incendiary grenade' },
    decoy: { color: '#bdb1ff', glyph: 'D', label: 'Decoy' },
    fire: { color: '#ff9a55', glyph: 'FIRE', label: 'Fire' }
  };
  const defaults = Object.freeze({
    enemies: true, teammates: true, cones: false, names: true, health: true,
    armor: true, weapons: false, grenades: true, equipment: true, bomb: true, spotted: true,
    boxes: false, boxFov: 90,
    rotate: false, follow: false, highContrast: false, reduceMotion: false,
    highRefresh: false, transparentBackground: false,
    competitiveColors: false, zoom: 1, maxRange: 0, density: 'comfortable', map: '', colors: defaultColors
  });
  const toggles = [
    ['show-enemies', 'enemies'], ['show-teammates', 'teammates'], ['show-cones', 'cones'],
    ['show-names', 'names'], ['show-health', 'health'], ['show-armor', 'armor'],
    ['show-weapons', 'weapons'], ['show-grenades', 'grenades'], ['show-equipment', 'equipment'], ['show-bomb', 'bomb'],
    ['show-spotted', 'spotted'], ['show-boxes', 'boxes'], ['rotate-map', 'rotate'], ['follow-local', 'follow'],
    ['high-contrast', 'highContrast'], ['reduce-motion', 'reduceMotion'], ['competitive-colors', 'competitiveColors'],
    ['high-refresh', 'highRefresh'], ['transparent-background', 'transparentBackground']
  ];
  const colorKeys = Object.keys(defaultColors);
  const itemLayers = { grenade: 'grenades', bomb: 'bomb', equipment: 'equipment' };
  // Estimated CS2 player geometry in hammer units; camera origin and angles come from the local snapshot.
  const BOX_EYE_HEIGHT = 64;
  const BOX_HEIGHT = 72;
  const BOX_HALF_WIDTH = 16;
  const BOX_NEAR = 8;

  const mapLabels = {
    demo_mirage: 'Mirage', de_mirage: 'Mirage', de_dust2: 'Dust II', de_anubis: 'Anubis', de_inferno: 'Inferno',
    de_ancient: 'Ancient', de_nuke: 'Nuke', de_cache: 'Cache'
  };

  function validMapKey(key) {
    return typeof key === 'string' && /^[a-z0-9_-]{1,128}$/i.test(key);
  }

  function mapLabel(key) {
    return Object.hasOwn(mapLabels, key) ? mapLabels[key] : key;
  }

  function readSettings() {
    try {
      const value = JSON.parse(localStorage.getItem(SETTINGS_KEY) || 'null');
      if (!value || value.version !== 1 || !value.settings || typeof value.settings !== 'object') return { ...defaults };
      const result = { ...defaults };
      for (const [, key] of toggles) {
        if (typeof value.settings[key] === 'boolean') result[key] = value.settings[key];
      }
      if (Number.isFinite(value.settings.zoom)) result.zoom = Math.max(1, Math.min(4, value.settings.zoom));
      if (Number.isFinite(value.settings.maxRange)) result.maxRange = Math.max(0, Math.min(500, value.settings.maxRange));
      if (Number.isFinite(value.settings.boxFov)) result.boxFov = Math.max(60, Math.min(120, value.settings.boxFov));
      if (value.settings.density === 'compact') result.density = 'compact';
      if (validMapKey(value.settings.map)) result.map = value.settings.map;
      result.colors = { ...defaultColors };
      for (const key of colorKeys) {
        const color = value.settings.colors?.[key];
        if (typeof color === 'string' && /^#[\da-f]{6}$/i.test(color)) result.colors[key] = color.toLowerCase();
      }
      return result;
    } catch (_) {
      return { ...defaults };
    }
  }

  function initSharing(panel, name, endpoint) {
    const isFunnel = name === 'funnel';
    const field = (suffix) => byId(`${name}-${suffix}`);
    const toggle = field('enabled');
    const password = field('password');
    const status = field('status');
    const addresses = field('addresses');
    let state;
    let busy = false;
    let refreshing = false;
    let revision = 0;
    let timer;
    let lastUrls = '';
    let message = '';
    field('settings').hidden = false;

    function render() {
      const available = state && state.available !== false;
      const active = Boolean(state?.enabled || state?.starting);
      toggle.disabled = busy || !available;
      password.disabled = busy;
      if (isFunnel) toggle.textContent = active ? 'Stop Funnel' : 'Start Funnel';
      else toggle.checked = active;
      field('password-entry').hidden = !available || active;
      field('details').hidden = !state?.enabled;
      field('generated').hidden = !state?.generatedPassword;
      field('key').textContent = state?.generatedPassword || '';
      const urls = state?.urls || [];
      const urlList = urls.join(' ');
      if (urlList !== lastUrls) {
        lastUrls = urlList;
        addresses.replaceChildren(...urls.map((url) => {
          const item = document.createElement('li');
          const link = document.createElement('a');
          link.href = url;
          link.textContent = url;
          item.append(link);
          return item;
        }));
      }
      const description = message || state?.error || (state?.starting ? 'Starting Tailscale Funnel…' : '');
      if (status.textContent !== description) status.textContent = description;
    }

    async function request(payload) {
      const response = await fetch(endpoint, {
        cache: 'no-store',
        method: payload ? 'POST' : 'GET',
        headers: { 'X-Sladar-Settings': '1', ...(payload && { 'Content-Type': 'application/json' }) },
        body: payload ? JSON.stringify(payload) : undefined
      });
      if (!response.ok) throw new Error(payload ? await response.text() : 'Could not read hosting status.');
      return response.json();
    }

    function scheduleRefresh() {
      if (isFunnel && !panel.hidden) {
        timer = setTimeout(refresh, state?.starting ? 350 : 2500);
      }
    }

    async function refresh() {
      clearTimeout(timer);
      if (panel.hidden || busy || refreshing) return;
      const current = revision;
      refreshing = true;
      try {
        const result = await request();
        if (current !== revision) return;
        state = result;
        if (message === 'Could not read hosting status.') message = '';
      } catch (_) {
        if (current !== revision) return;
        state = undefined;
        message = 'Could not read hosting status.';
      } finally {
        refreshing = false;
        if (current === revision) {
          render();
          scheduleRefresh();
        }
      }
    }

    toggle.addEventListener(isFunnel ? 'click' : 'change', async () => {
      if (busy) return;
      const enabled = isFunnel ? !state?.enabled && !state?.starting : toggle.checked;
      clearTimeout(timer);
      revision += 1;
      busy = true;
      toggle.disabled = true;
      password.disabled = true;
      message = enabled ? 'Starting sharing…' : 'Stopping sharing…';
      render();
      try {
        state = await request({ action: enabled ? 'enable' : 'disable', password: enabled ? password.value : '' });
        password.value = '';
        message = '';
      } catch (error) {
        message = error instanceof TypeError ? 'Could not reach Sladar.' : error.message;
        try { state = await request(); } catch (_) { state = undefined; }
      } finally {
        busy = false;
        render();
        scheduleRefresh();
      }
    });
    return refresh;
  }

  function init() {
    const canvas = byId('radar');
    const ctx = canvas.getContext('2d');
    const sidePanel = byId('side-panel');
    const panelTitle = byId('side-panel-title');
    const closePanelButton = byId('close-panel');
    const rosterPanel = byId('roster-panel');
    const settingsPanel = byId('settings');
    const players = { title: 'Players', content: rosterPanel, toggle: byId('toggle-roster') };
    const settings = { title: 'Settings', content: settingsPanel, toggle: byId('toggle-settings') };
    const hosting = { title: 'Hosting', content: byId('hosting'), toggle: byId('toggle-hosting') };
    const hostingLocal = location.hostname === 'localhost' || location.hostname === '127.0.0.1';
    hosting.toggle.hidden = !hostingLocal;
    let activePanel = null;
    const inspector = byId('inspector');
    const detailFields = ['name', 'state', 'team', 'health', 'armor', 'weapon', 'position']
      .map((field) => byId(`detail-${field}`));
    const reducedMotion = window.matchMedia('(prefers-reduced-motion: reduce)');
    if (!ctx) return;
    const grid = [new Path2D(), new Path2D()];
    for (let value = 0; value <= 1200; value += 50) {
      const path = grid[value % 200 === 0 ? 0 : 1];
      path.moveTo(value, 0); path.lineTo(value, 1200);
      path.moveTo(0, value); path.lineTo(1200, value);
    }
    const labelWidths = new Map();
    const ui = {
      statusPill: byId('status-pill'), statusText: byId('status-text'), mapName: byId('map-name'), mapSelect: byId('map-select'),
      playerCount: byId('player-count'), empty: byId('empty-state'), emptyTitle: byId('empty-title'),
      emptyDetail: byId('empty-detail'), roster: byId('roster'), search: byId('roster-search'),
      teamFilter: byId('team-filter'), sort: byId('sort-by'), diagnostic: byId('diagnostic'),
      zoom: byId('zoom-range'), zoomValue: byId('zoom-value'), range: byId('max-range'), density: byId('density'),
      mapControls: byId('map-controls'), boxFov: byId('box-fov'), boxFovValue: byId('box-fov-value'),
      refreshFps: byId('refresh-fps')
    };
    const state = {
      snapshot: null, local: null, motion: null, lastSnapshotAt: null, snapshotInterval: null,
      boxOverlay: [],
      map: null, mapArtwork: null, mapBounds: null, mapKey: '', mapGeneration: 0, mapError: '',
      mapKeys: [], mapCatalogUnavailable: false, catalogRequest: 0, lastSequence: null,
      streamOpenedAt: null, initialSnapshotAge: 0,
      mapReport: null, selectedId: null, connected: false, attempted: false, settings: readSettings(), pending: false,
      layout: null, rosterSignature: '', statusSignature: '', lastRoster: 0, fpsFrames: 0, fpsSince: 0,
      view: { panX: 0, panY: 0 }, pointers: new Map(), tap: null, pinch: null, width: 1, height: 1, dpr: 1
    };

    function saveSettings() {
      try { localStorage.setItem(SETTINGS_KEY, JSON.stringify({ version: 1, settings: state.settings })); } catch (_) { /* storage is optional */ }
    }

    function updateBoxFovControl() {
      ui.boxFov.value = String(state.settings.boxFov);
      ui.boxFovValue.textContent = `${state.settings.boxFov}°`;
      ui.boxFov.disabled = !state.settings.boxes;
    }

    function applySettings() {
      for (const [id, key] of toggles) byId(id).checked = state.settings[key];
      for (const key of colorKeys) byId(`color-${key}`).value = state.settings.colors[key];
      updateZoomControl();
      updateBoxFovControl();
      ui.range.value = String(state.settings.maxRange);
      ui.density.value = state.settings.density;
      byId('range-value').textContent = state.settings.maxRange ? `${state.settings.maxRange} m` : 'Unlimited';
      ui.mapControls.hidden = state.settings.boxes;
      ui.mapSelect.disabled = state.snapshot?.source === 'demo' || state.settings.boxes;
      document.body.classList.toggle('compact', state.settings.density === 'compact');
      document.body.classList.toggle('high-contrast', state.settings.highContrast);
      document.body.classList.toggle('reduce-motion', state.settings.reduceMotion);
      document.body.classList.toggle('transparent-bg', state.settings.transparentBackground);
      if (!state.settings.highRefresh) {
        state.fpsFrames = 0;
        state.fpsSince = 0;
        ui.refreshFps.textContent = '';
      }
      if (state.settings.reduceMotion) state.motion = null;
      requestDraw();
    }

    function frame(now) {
      state.pending = false;
      render(now);
      if (state.settings.highRefresh) {
        state.fpsFrames += 1;
        if (state.fpsSince === 0) state.fpsSince = now;
        if (now - state.fpsSince >= 1000) {
          const hz = Math.round(state.fpsFrames * 1000 / (now - state.fpsSince));
          ui.refreshFps.textContent = ` · ${hz} Hz`;
          state.fpsFrames = 0;
          state.fpsSince = now;
        }
      }
      if (state.motion || state.settings.highRefresh) requestDraw();
    }

    function requestDraw() {
      if (state.pending) return;
      state.pending = true;
      requestAnimationFrame(frame);
    }

    function resize() {
      const rect = canvas.getBoundingClientRect();
      state.width = Math.max(1, rect.width);
      state.height = Math.max(1, rect.height);
      state.dpr = Math.min(2, window.devicePixelRatio || 1);
      canvas.width = Math.round(state.width * state.dpr);
      canvas.height = Math.round(state.height * state.dpr);
      requestDraw();
    }

    function affiliation(player) {
      if (player.local) return 'local';
      const localTeam = state.snapshot?.localTeam;
      if ((localTeam !== 2 && localTeam !== 3) || (player.team !== 2 && player.team !== 3)) return 'unknown';
      return player.team === localTeam ? 'team' : 'enemy';
    }

    function playerColor(player) {
      const colors = state.settings.colors;
      if (!player.alive) return colors.dead;
      const relation = affiliation(player);
      if (relation === 'team' && state.settings.competitiveColors && Number.isInteger(player.competitiveColor)) {
        return competitiveColors[player.competitiveColor] ?? colors.team;
      }
      return colors[relation];
    }

    function teamLabel(player, relation) {
      const team = player.team === 2 ? 'T' : player.team === 3 ? 'CT' : 'Unknown team';
      if (relation === 'unknown') return team;
      const relationLabel = { local: 'Local', team: 'Teammate', enemy: 'Enemy' }[relation];
      return `${relationLabel} · ${team}`;
    }

    function distanceFromLocal(player) {
      const local = state.local;
      if (!local) return 0;
      return Math.hypot(player.position.x - local.position.x, player.position.y - local.position.y,
        player.position.z - local.position.z) * 0.0254;
    }

    function visiblePlayer(player) {
      if (!player || !Number.isFinite(player.position.x) || !Number.isFinite(player.position.y)) return false;
      if (state.settings.maxRange && distanceFromLocal(player) > state.settings.maxRange) return false;
      const relation = affiliation(player);
      if (relation === 'team') return state.settings.teammates;
      if (relation === 'enemy') return state.settings.enemies;
      return true;
    }

    function updateStatus() {
      const lastUpdate = state.lastSnapshotAt ?? state.streamOpenedAt;
      const age = lastUpdate === null ? null : performance.now() - lastUpdate;
      const stale = state.connected && age !== null && age >= STALE_AFTER_MS;
      const fresh = state.connected && state.lastSequence !== null && !stale;
      const mode = fresh ? state.snapshot?.source : undefined;
      const degraded = fresh && state.snapshot?.degraded;
      const ageSeconds = !fresh && state.snapshot && age !== null ? Math.floor(age / 1000) : null;
      const count = state.snapshot?.players.length || 0;
      const diagnostic = mode === 'demo' ? 'Synthetic data' : fresh ? state.snapshot?.diagnostic : '';
      const boxes = state.settings.boxes;
      const autoNote = !boxes && mode && mode !== 'demo' && !state.settings.map && !state.mapKey
        ? mapSourceNotes[state.mapReport] || 'Choose a map to calibrate positions.' : '';
      const boxNote = boxes && fresh && !boxCamera(state.local, localYaw(), state.width, state.height)
        ? 'Local view angles unavailable; boxes need eye angles.' : '';
      const signature = JSON.stringify([mode, stale, degraded, ageSeconds, state.connected, state.attempted, count,
        diagnostic, state.mapKey, Boolean(state.mapArtwork), state.mapError, autoNote, state.mapCatalogUnavailable,
        boxes, boxNote]);
      if (signature === state.statusSignature) return;
      state.statusSignature = signature;

      const feed = stale ? 'stale' : degraded ? 'degraded' : mode === 'live' || mode === 'demo' ? mode : 'offline';
      ui.statusPill.className = `status-pill is-${feed}`;
      ui.statusText.textContent = feed === 'stale' ? 'Stale' : feed === 'degraded' ? 'Degraded'
        : feed === 'live' ? 'Live' : feed === 'demo' ? 'Demo'
        : !state.connected ? (state.attempted ? 'Reconnecting' : 'Connecting')
          : mode === 'waiting' ? 'Waiting for CS2' : 'Connecting';
      ui.mapName.textContent = boxes ? 'Enemy boxes' : state.mapKey ? mapLabel(state.mapKey) : 'Radar';
      ui.playerCount.textContent = String(count);

      const mapNote = boxes ? '' : state.mapError || (state.mapKey && !state.mapArtwork ? 'Loading map…' : '');
      const connectionNote = ageSeconds === null ? (stale ? 'Waiting for the first snapshot.' : '')
        : `Last snapshot ${ageSeconds}s ago`;
      const sourceNote = !fresh && state.snapshot?.source === 'demo' ? 'Synthetic data' : diagnostic;
      const catalogNote = !boxes && state.mapCatalogUnavailable ? 'Map list unavailable.' : '';
      ui.empty.hidden = Boolean(count || state.mapArtwork) || boxes;
      ui.diagnostic.textContent = [connectionNote, sourceNote || (!count && mode === 'live' ? 'No players detected.' : ''),
        mapNote, boxNote, ui.empty.hidden ? autoNote : '', catalogNote].filter(Boolean).join(' · ');

      if (!ui.empty.hidden) {
        ui.emptyTitle.textContent = state.mapKey ? (state.mapError ? 'Map unavailable' : 'Loading map')
          : !state.connected ? (state.attempted ? 'Reconnecting' : 'Connecting')
            : mode === 'waiting' ? 'Waiting for CS2' : 'No map selected';
        ui.emptyDetail.textContent = state.mapKey ? state.mapError : !state.connected ? 'Waiting for Sladar.'
          : autoNote || 'Choose your current map from the menu.';
      }
    }

    function detectedMap() {
      const report = state.mapReport;
      if (report === null || report === 'disabled') return state.snapshot?.map || '';
      return report.startsWith('map ') ? report.slice(4) : '';
    }

    function applyMapChoice(reload = false) {
      const demo = state.snapshot?.source === 'demo';
      const detected = detectedMap();
      const autoKey = validMapKey(detected) ? detected : '';
      const key = demo ? 'demo_mirage' : state.settings.map || autoKey;
      const selected = demo ? 'de_mirage' : state.settings.map;
      ui.mapSelect.options[0].textContent = autoKey ? `Auto · ${mapLabel(autoKey)}` : 'Auto';
      ui.mapSelect.disabled = demo || state.settings.boxes;
      ui.mapSelect.value = selected;
      if (!state.snapshot) return;
      const changed = key !== state.mapKey;
      if (changed) {
        state.mapKey = key;
        state.motion = null;
        state.view.panX = 0;
        state.view.panY = 0;
      }
      if (changed || (reload && key)) void loadMap(key);
    }

    async function loadMapCatalog() {
      const request = ++state.catalogRequest;
      try {
        const response = await fetch('/api/maps', { cache: 'no-store' });
        if (!response.ok) throw new Error('Map list unavailable');
        const keys = await response.json();
        if (!Array.isArray(keys)) throw new Error('Invalid map list');
        if (request !== state.catalogRequest) return;
        state.mapKeys = [...new Set(keys.filter(validMapKey))];
        state.mapCatalogUnavailable = false;
      } catch (_) {
        if (request !== state.catalogRequest) return;
        state.mapCatalogUnavailable = true;
      }
      refreshMapOptions();
      updateStatus();
    }

    function refreshMapOptions(reload = false) {
      const keys = [...state.mapKeys];
      if (state.settings.map && !keys.includes(state.settings.map)) keys.push(state.settings.map);
      if (state.snapshot?.source === 'demo' && !keys.includes('de_mirage')) keys.push('de_mirage');
      keys.sort((a, b) => mapLabel(a).localeCompare(mapLabel(b)));
      ui.mapSelect.replaceChildren(new Option('Auto', ''), ...keys.map((key) => new Option(mapLabel(key), key)));
      applyMapChoice(reload);
    }

    function motionRemaining(motion, now) {
      return motion ? Math.max(0, Math.min(1, 1 - (now - motion.start) / motion.duration)) : 0;
    }

    function movePoses(poses, remaining) {
      for (const pose of poses.values()) {
        pose.position.x = pose.target.position.x + pose.dx * remaining;
        pose.position.y = pose.target.position.y + pose.dy * remaining;
        pose.position.z = pose.target.position.z + pose.dz * remaining;
        pose.yaw = pose.target.yaw == null ? null : pose.target.yaw + pose.yawOffset * remaining;
      }
    }

    function nextPoses(previous, current, priorPoses, maxJump, sameEntity) {
      const previousById = new Map(previous.map((entity) => [entity.id, entity]));
      const poses = new Map();
      for (const target of current) {
        const last = previousById.get(target.id);
        if (!last || !sameEntity(last, target) ||
            !(Math.hypot(last.position.x - target.position.x, last.position.y - target.position.y,
              last.position.z - target.position.z) <= maxJump)) continue;
        const from = priorPoses?.get(target.id) || last;
        const dx = from.position.x - target.position.x;
        const dy = from.position.y - target.position.y;
        const dz = from.position.z - target.position.z;
        // Wrap to [-180, 180) to take the shortest turn through north.
        const yawOffset = Number.isFinite(from.yaw) && Number.isFinite(target.yaw)
          ? ((from.yaw - target.yaw + 180) % 360 + 360) % 360 - 180 : 0;
        if (dx || dy || dz || yawOffset) {
          poses.set(target.id, { target, dx, dy, dz, yawOffset, position: {}, yaw: null });
        }
      }
      movePoses(poses, 1);
      return poses;
    }

    function samePlayer(a, b) {
      return a.name === b.name && a.team === b.team && a.local === b.local;
    }

    function trackMotion(snapshot, now, reset, firstSnapshot) {
      const previous = state.snapshot;
      const elapsed = now - state.lastSnapshotAt;
      state.lastSnapshotAt = firstSnapshot ? now - state.initialSnapshotAge : now;
      const prior = state.motion;
      state.motion = null;
      if (reset || !previous || elapsed > 500) {
        state.snapshotInterval = null;
        return;
      }
      if (state.settings.reduceMotion || reducedMotion.matches) return;

      // A burst of queued events can arrive within one frame. Keep the last
      // rendered pose as the starting point and average out arrival jitter.
      const interval = Math.max(32, Math.min(150, elapsed));
      state.snapshotInterval = state.snapshotInterval === null ? interval
        : state.snapshotInterval * 0.8 + interval * 0.2;
      const players = nextPoses(previous.players, snapshot.players, prior?.players, 256,
        (a, b) => samePlayer(a, b) && a.alive === b.alive);
      const items = nextPoses(previous.items, snapshot.items, prior?.items, 640,
        (a, b) => b.kind !== 'equipment' && a.kind === b.kind && a.name === b.name && a.grenadeType === b.grenadeType &&
          b.grenadeType !== 'fire' && b.smokeActive !== true && a.smokeActive === b.smokeActive);
      if (players.size || items.size) {
        state.motion = { players, items, start: now, duration: state.snapshotInterval };
      }
    }

    function acceptSnapshot(snapshot) {
      if (!snapshot || !Array.isArray(snapshot.players) || !Array.isArray(snapshot.items) ||
          !Number.isSafeInteger(snapshot.sequence) || snapshot.sequence < 0) return;
      const firstSnapshot = state.lastSequence === null;
      if (!firstSnapshot && snapshot.sequence <= state.lastSequence) return;
      state.lastSequence = snapshot.sequence;
      const modeChanged = snapshot.source !== state.snapshot?.source;
      const usesSnapshotMap = state.mapReport === null || state.mapReport === 'disabled';
      const mapChanged = usesSnapshotMap && snapshot.map !== state.snapshot?.map;
      if (state.selectedId !== null) {
        const previous = state.snapshot?.players.find((player) => player.id === state.selectedId);
        const next = snapshot.players.find((player) => player.id === state.selectedId);
        if (!previous || !next || !samePlayer(previous, next)) state.selectedId = null;
      }
      trackMotion(snapshot, performance.now(), firstSnapshot || modeChanged || mapChanged, firstSnapshot);
      state.snapshot = snapshot;
      state.local = snapshot.players.find((player) => player.local) || null;
      if (firstSnapshot || modeChanged || mapChanged) {
        state.selectedId = null;
        refreshMapOptions(firstSnapshot);
      }
      updateStatus();
      renderRoster(firstSnapshot);
      updateInspector();
      requestDraw();
    }

    function updateInspector() {
      if (rosterPanel.hidden) return;
      const player = state.selectedId === null ? null : state.snapshot?.players.find((entry) => entry.id === state.selectedId);
      if (inspector.hidden !== !player) inspector.hidden = !player;
      if (!player) return;
      const { x, y, z } = player.position;
      const spotted = player.spotted == null ? 'Spotted unavailable' : player.spotted ? 'Engine reports spotted' : 'Not spotted';
      const values = [
        player.name || `Player ${player.id}`,
        `${player.alive ? 'Alive' : 'Dead'} · ${spotted}${player.local ? ' · Local player' : ''}`,
        teamLabel(player, affiliation(player)), String(player.health), player.armor == null ? '—' : String(player.armor),
        player.weapon || '—', `X ${x.toFixed(1)} · Y ${y.toFixed(1)} · Z ${z.toFixed(1)}`
      ];
      detailFields.forEach((field, index) => {
        if (field.textContent !== values[index]) field.textContent = values[index];
      });
    }

    function showPanel(panel) {
      if (panel === activePanel) return;
      if (activePanel) {
        activePanel.content.hidden = true;
        activePanel.toggle.setAttribute('aria-expanded', 'false');
      }
      activePanel = panel;
      sidePanel.hidden = !panel;
      if (!panel) return;
      panelTitle.textContent = panel.title;
      panel.content.hidden = false;
      panel.toggle.setAttribute('aria-expanded', 'true');
      if (panel === players) {
        renderRoster(true);
        updateInspector();
      } else if (panel === hosting) {
        refreshHosting();
      }
    }

    function closePanel() {
      const toggle = activePanel?.toggle;
      showPanel(null);
      toggle?.focus({ preventScroll: true });
    }

    function selectPlayer(id) {
      state.selectedId = id;
      if (!rosterPanel.hidden) {
        renderRoster(true);
        updateInspector();
      }
      requestDraw();
    }

    function renderRoster(force = false) {
      const now = performance.now();
      if (!force && (rosterPanel.hidden || now - state.lastRoster < 250)) return;
      state.lastRoster = now;
      const focusedId = document.activeElement?.dataset?.playerId || null;
      const query = ui.search.value.trim().toLowerCase();
      const players = (state.snapshot?.players || []).filter((player) => {
        const relation = affiliation(player);
        if (ui.teamFilter.value === 'enemy' && relation !== 'enemy') return false;
        if (ui.teamFilter.value === 'team' && relation !== 'team' && relation !== 'local') return false;
        return !query || `${player.name} ${player.weapon}`.toLowerCase().includes(query);
      });
      players.sort((a, b) => {
        if (ui.sort.value === 'health') return b.health - a.health || a.name.localeCompare(b.name);
        if (ui.sort.value === 'team') return a.team - b.team || a.name.localeCompare(b.name);
        return a.name.localeCompare(b.name);
      });
      const signature = JSON.stringify([state.selectedId, state.snapshot?.localTeam, players.map((player) =>
        [player.id, player.name, player.team, player.local, player.alive, player.health, player.weapon, player.spotted,
          playerColor(player)])]);
      if (!force && signature === state.rosterSignature) return;
      state.rosterSignature = signature;
      const fragment = document.createDocumentFragment();
      if (!players.length) {
        const empty = document.createElement('li');
        empty.className = 'roster-empty';
        empty.textContent = state.snapshot?.players.length ? 'No players match these filters.' : 'No player data received.';
        fragment.append(empty);
      }
      for (const player of players) {
        const item = document.createElement('li');
        const button = document.createElement('button');
        button.type = 'button';
        button.dataset.playerId = String(player.id);
        button.className = `roster-item${player.id === state.selectedId ? ' is-selected' : ''}`;
        button.setAttribute('aria-pressed', player.id === state.selectedId ? 'true' : 'false');
        const marker = document.createElement('span');
        const relation = affiliation(player);
        marker.className = 'team-marker';
        marker.style.backgroundColor = playerColor(player);
        marker.setAttribute('aria-hidden', 'true');
        const identity = document.createElement('span');
        const name = document.createElement('span');
        name.className = 'roster-name';
        name.textContent = player.name || `Player ${player.id}`;
        const weapon = document.createElement('span');
        weapon.className = 'roster-weapon';
        weapon.textContent = `${teamLabel(player, relation)} · ${player.weapon || 'Unknown weapon'}${player.spotted ? ' · spotted' : ''}`;
        identity.append(name, weapon);
        const health = document.createElement('span');
        health.className = `roster-health${player.alive ? '' : ' is-dead'}`;
        health.textContent = player.alive ? `${player.health} HP` : 'DEAD';
        button.append(marker, identity, health);
        button.addEventListener('click', () => selectPlayer(player.id));
        item.append(button);
        fragment.append(item);
      }
      ui.roster.replaceChildren(fragment);
      if (focusedId) {
        const target = [...ui.roster.querySelectorAll('button[data-player-id]')]
          .find((button) => button.dataset.playerId === focusedId);
        target?.focus({ preventScroll: true });
      }
    }

    function sourceLayout() {
      const real = Boolean(state.mapArtwork && state.map);
      const width = state.mapBounds?.width ?? (real ? state.mapArtwork.width : 1200);
      const height = state.mapBounds?.height ?? (real ? state.mapArtwork.height : 1200);
      const fit = Math.min(Math.max(1, state.width - 36) / width, Math.max(1, state.height - 126) / height);
      const local = state.motion?.players.get(state.local?.id) || state.local;
      const rotate = state.settings.rotate && Number.isFinite(local?.yaw) ? (local.yaw - 90) * Math.PI / 180 : 0;
      let center = { x: (state.mapBounds?.x ?? 0) + width / 2, y: (state.mapBounds?.y ?? 0) + height / 2 };
      if (state.settings.follow && local) center = worldPixel(local.position, real);
      return { real, scale: fit * state.settings.zoom, center, rotate, cos: Math.cos(rotate), sin: Math.sin(rotate) };
    }

    function worldPixel(position, real = Boolean(state.mapArtwork && state.map)) {
      if (real) {
        return { x: (position.x - state.map.positionX) / state.map.scale,
          y: (state.map.positionY - position.y) / state.map.scale };
      }
      return { x: (position.x + 16384) / 32, y: (16384 - position.y) / 32 };
    }

    function projectWorld(position) {
      const layout = state.layout;
      const pixel = worldPixel(position, layout.real);
      const x = (pixel.x - layout.center.x) * layout.scale;
      const y = (pixel.y - layout.center.y) * layout.scale;
      return { x: state.width / 2 + state.view.panX + x * layout.cos - y * layout.sin,
        y: state.height / 2 + state.view.panY + x * layout.sin + y * layout.cos };
    }

    function applyMapTransform(layout) {
      ctx.translate(state.width / 2 + state.view.panX, state.height / 2 + state.view.panY);
      ctx.rotate(layout.rotate);
      ctx.scale(layout.scale, layout.scale);
      ctx.translate(-layout.center.x, -layout.center.y);
    }

    function drawSchematic(layout) {
      ctx.lineWidth = 1 / layout.scale;
      ctx.strokeStyle = 'rgba(104,164,157,.055)';
      ctx.stroke(grid[1]);
      ctx.strokeStyle = 'rgba(104,164,157,.18)';
      ctx.stroke(grid[0]);
    }

    function drawPlayer(player, labels) {
      const pose = state.motion?.players.get(player.id) || player;
      const point = projectWorld(pose.position);
      if (point.x < -80 || point.y < -80 || point.x > state.width + 80 || point.y > state.height + 80) return;
      const local = player.local;
      const color = playerColor(player);
      const hasDirection = Number.isFinite(pose.yaw);
      const direction = hasDirection ? -pose.yaw * Math.PI / 180 + state.layout.rotate : 0;
      if (hasDirection && player.alive && state.settings.cones) {
        ctx.fillStyle = `${color}18`;
        ctx.beginPath(); ctx.moveTo(point.x, point.y);
        ctx.arc(point.x, point.y, 82, direction - 0.58, direction + 0.58); ctx.closePath(); ctx.fill();
        ctx.strokeStyle = `${color}35`; ctx.lineWidth = 1;
        ctx.stroke();
      }
      if (player.id === state.selectedId) {
        ctx.strokeStyle = '#ffffff'; ctx.lineWidth = 1.5;
        ctx.beginPath(); ctx.arc(point.x, point.y, 16, 0, Math.PI * 2); ctx.stroke();
      }
      if (local) {
        ctx.strokeStyle = color; ctx.lineWidth = 1.5;
        ctx.beginPath(); ctx.arc(point.x, point.y, 13, 0, Math.PI * 2); ctx.stroke();
      }
      if (state.settings.health) {
        ctx.strokeStyle = 'rgba(0,0,0,.65)'; ctx.lineWidth = 4;
        ctx.beginPath(); ctx.arc(point.x, point.y, 10, -Math.PI / 2, Math.PI * 1.5); ctx.stroke();
        ctx.strokeStyle = color; ctx.lineWidth = 2.5;
        ctx.beginPath(); ctx.arc(point.x, point.y, 10, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * Math.max(0, Math.min(100, player.health)) / 100); ctx.stroke();
      } else {
        ctx.fillStyle = color; ctx.beginPath(); ctx.arc(point.x, point.y, 7, 0, Math.PI * 2); ctx.fill();
      }
      ctx.fillStyle = color; ctx.beginPath(); ctx.arc(point.x, point.y, 3.5, 0, Math.PI * 2); ctx.fill();
      if (hasDirection && player.alive) {
        ctx.strokeStyle = color; ctx.lineWidth = 2;
        ctx.beginPath(); ctx.moveTo(point.x, point.y);
        ctx.lineTo(point.x + Math.cos(direction) * 16, point.y + Math.sin(direction) * 16); ctx.stroke();
      }
      if (state.settings.armor && Number.isFinite(player.armor) && player.armor > 0) {
        ctx.strokeStyle = '#7aa9f0'; ctx.lineWidth = 2;
        ctx.beginPath(); ctx.arc(point.x, point.y, 13, Math.PI * 0.2, Math.PI * 0.2 + Math.PI * 0.6 * Math.min(100, player.armor) / 100); ctx.stroke();
      }
      if (state.settings.spotted && player.spotted) {
        ctx.fillStyle = '#f0b56b';
        ctx.beginPath(); ctx.moveTo(point.x, point.y - 19); ctx.lineTo(point.x + 4, point.y - 15);
        ctx.lineTo(point.x, point.y - 11); ctx.lineTo(point.x - 4, point.y - 15); ctx.closePath(); ctx.fill();
      }
      const lines = [];
      if (state.settings.names) lines.push(`${player.name || `Player ${player.id}`}${player.alive ? '' : ' · DEAD'}`);
      if (state.settings.weapons && player.weapon) lines.push(player.weapon);
      if (lines.length) {
        const selected = player.id === state.selectedId;
        labels.push({ lines, point, priority: selected ? 2 : local ? 1 : 0, selected });
      }
    }

    function drawLabels(labels) {
      const occupied = [];
      ctx.textAlign = 'center';
      for (const { lines, point, selected, below, color } of labels.sort((a, b) => b.priority - a.priority)) {
        const font = `${selected ? '600' : '500'} 10px system-ui`;
        ctx.font = font;
        let width = 0;
        for (const line of lines) {
          const key = `${font}:${line}`;
          let measured = labelWidths.get(key);
          if (measured === undefined) {
            measured = ctx.measureText(line).width;
            if (labelWidths.size >= 256) labelWidths.clear();
            labelWidths.set(key, measured);
          }
          width = Math.max(width, measured);
        }
        const halfWidth = width / 2 + 3;
        const baseline = point.y + (below ? 21 : -22);
        const bounds = { left: point.x - halfWidth, right: point.x + halfWidth,
          top: baseline - 10, bottom: baseline + 3 + (lines.length - 1) * 12 };
        if (occupied.some((box) => bounds.left < box.right && bounds.right > box.left &&
          bounds.top < box.bottom && bounds.bottom > box.top)) continue;
        occupied.push(bounds);
        lines.forEach((line, index) => {
          const y = baseline + index * 12;
          ctx.lineWidth = 3; ctx.strokeStyle = 'rgba(4,8,10,.9)'; ctx.strokeText(line, point.x, y);
          ctx.fillStyle = color || (index === 0 ? '#e7f0f2' : '#a8b9be'); ctx.fillText(line, point.x, y);
        });
      }
      ctx.textAlign = 'start';
    }

    function drawItem(item, labels) {
      if (!Object.hasOwn(itemLayers, item.kind) || !state.settings[itemLayers[item.kind]]) return;
      const local = state.local;
      if (state.settings.maxRange && local && Math.hypot(item.position.x - local.position.x,
        item.position.y - local.position.y, item.position.z - local.position.z) * 0.0254 > state.settings.maxRange) return;
      const point = projectWorld(state.motion?.items.get(item.id)?.position || item.position);
      if (!Number.isFinite(point.x) || !Number.isFinite(point.y)) return;
      const bomb = item.kind === 'bomb';
      const equipment = item.kind === 'equipment';
      const marker = Object.hasOwn(grenadeMarkers, item.grenadeType) ? grenadeMarkers[item.grenadeType] : null;
      const color = marker?.color ?? state.settings.colors.item;
      const smoke = item.grenadeType === 'smoke' && item.smokeActive === true;
      const fire = item.grenadeType === 'fire';
      const unitsPerPixel = state.layout.real ? state.map.scale : 32;
      const radius = smoke ? Math.min(Math.hypot(state.width, state.height),
        Math.max(13, 144 * state.layout.scale / unitsPerPixel)) : 0;
      const margin = Math.max(80, radius + 2);
      if (point.x < -margin || point.y < -margin || point.x > state.width + margin ||
          point.y > state.height + margin) return;
      if (smoke) {
        // Display an approximate footprint centered on the reported detonation.
        ctx.beginPath();
        ctx.arc(point.x, point.y, radius, 0, Math.PI * 2);
        ctx.fillStyle = '#a0a6ad66';
        ctx.strokeStyle = color;
        ctx.lineWidth = 1.5;
        ctx.fill();
        ctx.stroke();
      }

      ctx.strokeStyle = color;
      ctx.fillStyle = '#121820';
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      if (bomb || fire) {
        ctx.roundRect(point.x - (bomb ? 11 : 14), point.y - 7, bomb ? 22 : 28, 14, 3);
      } else if (equipment) {
        ctx.moveTo(point.x, point.y - 6);
        ctx.lineTo(point.x + 6, point.y);
        ctx.lineTo(point.x, point.y + 6);
        ctx.lineTo(point.x - 6, point.y);
        ctx.closePath();
      } else {
        ctx.arc(point.x, point.y, smoke ? 3 : 9, 0, Math.PI * 2);
      }
      ctx.fill(); ctx.stroke();
      if (!equipment && !smoke) {
        ctx.font = '700 8px system-ui';
        ctx.textAlign = 'center';
        ctx.fillStyle = color;
        ctx.fillText(bomb ? 'C4' : marker?.glyph ?? 'G', point.x, point.y + 3);
        ctx.textAlign = 'start';
      }
      if (!fire && (bomb || smoke || equipment || state.settings.zoom > 1.35)) {
        const label = smoke ? 'Smoke' : marker?.label ?? item.name;
        const labelPoint = smoke ? { x: point.x, y: point.y - 4 } : point;
        labels.push({ lines: [label], point: labelPoint, below: true, color, priority: bomb ? 4 : smoke ? 3 : 0 });
      }
    }

    function localYaw() {
      return state.motion?.players.get(state.local?.id)?.yaw ?? state.local?.yaw;
    }

    function boxCamera(local, yaw, width, height) {
      if (!local || !Number.isFinite(local.position?.x) || !Number.isFinite(local.position?.y) ||
          !Number.isFinite(local.position?.z) || !Number.isFinite(yaw) || !Number.isFinite(local.pitch)) return null;
      const radians = yaw * Math.PI / 180;
      const pitch = local.pitch * Math.PI / 180;
      const cp = Math.cos(pitch), sp = Math.sin(pitch);
      const cy = Math.cos(radians), sy = Math.sin(radians);
      return {
        origin: { x: local.position.x, y: local.position.y, z: local.position.z + BOX_EYE_HEIGHT },
        forward: { x: cp * cy, y: cp * sy, z: -sp },
        right: { x: sy, y: -cy, z: 0 },
        up: { x: sp * cy, y: sp * sy, z: cp },
        focal: (width / 2) / Math.tan(state.settings.boxFov * Math.PI / 360)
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
      return { x: width / 2 + camX * camera.focal / depth,
        y: height / 2 - camY * camera.focal / depth, depth };
    }

    function enemyBox(player, camera, width, height) {
      const pose = state.motion?.players.get(player.id) || player;
      const p = pose.position;
      if (!Number.isFinite(p.x) || !Number.isFinite(p.y) || !Number.isFinite(p.z)) return null;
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

    function drawEnemyBox(box) {
      const { player, left, top, right, bottom } = box;
      const color = playerColor(player);
      const width = right - left, height = bottom - top;
      ctx.strokeStyle = color;
      ctx.lineWidth = 1.5;
      ctx.strokeRect(left, top, width, height);
      const corner = Math.max(5, Math.min(12, Math.min(width, height) * 0.25));
      ctx.strokeStyle = '#ffffff';
      ctx.lineWidth = 2;
      ctx.beginPath();
      ctx.moveTo(left, top + corner); ctx.lineTo(left, top); ctx.lineTo(left + corner, top);
      ctx.moveTo(right - corner, top); ctx.lineTo(right, top); ctx.lineTo(right, top + corner);
      ctx.moveTo(left, bottom - corner); ctx.lineTo(left, bottom); ctx.lineTo(left + corner, bottom);
      ctx.moveTo(right - corner, bottom); ctx.lineTo(right, bottom); ctx.lineTo(right, bottom - corner);
      ctx.stroke();
      if (player.id === state.selectedId) {
        ctx.strokeStyle = '#ffffff'; ctx.lineWidth = 1;
        ctx.setLineDash([4, 3]);
        ctx.strokeRect(left - 4, top - 4, width + 8, height + 8);
        ctx.setLineDash([]);
      }
      if (state.settings.health) {
        const barTop = bottom + 4;
        ctx.fillStyle = 'rgba(0,0,0,.7)';
        ctx.fillRect(left, barTop, width, 4);
        ctx.fillStyle = color;
        ctx.fillRect(left, barTop, width * Math.max(0, Math.min(100, player.health)) / 100, 4);
      }
      const lines = [];
      if (state.settings.names) lines.push(`${player.name || `Player ${player.id}`} · ${Math.round(box.distance)} m`);
      if (state.settings.weapons && player.weapon) lines.push(player.weapon);
      if (!lines.length) return;
      ctx.font = '600 10px system-ui';
      ctx.textAlign = 'center';
      const x = Math.max(60, Math.min(state.width - 60, (left + right) / 2));
      const baseY = Math.max(14, top - 8 - (lines.length - 1) * 12);
      lines.forEach((line, index) => {
        const y = baseY + index * 12;
        ctx.lineWidth = 3; ctx.strokeStyle = 'rgba(4,8,10,.9)'; ctx.strokeText(line, x, y);
        ctx.fillStyle = index === 0 ? '#e7f0f2' : '#a8b9be'; ctx.fillText(line, x, y);
      });
      ctx.textAlign = 'start';
    }

    function drawBoxView() {
      if (!state.settings.transparentBackground) {
        ctx.fillStyle = '#0d1015';
        ctx.fillRect(0, 0, state.width, state.height);
      }
      const cx = state.width / 2, cy = state.height / 2;
      ctx.strokeStyle = 'rgba(231,240,242,.45)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(cx - 12, cy); ctx.lineTo(cx - 5, cy);
      ctx.moveTo(cx + 5, cy); ctx.lineTo(cx + 12, cy);
      ctx.moveTo(cx, cy - 12); ctx.lineTo(cx, cy - 5);
      ctx.moveTo(cx, cy + 5); ctx.lineTo(cx, cy + 12);
      ctx.stroke();
      state.boxOverlay = [];
      const camera = boxCamera(state.local, localYaw(), state.width, state.height);
      if (!camera || !state.snapshot) return;
      const boxes = [];
      for (const player of state.snapshot.players) {
        if (!player.alive || affiliation(player) !== 'enemy' || !visiblePlayer(player)) continue;
        const box = enemyBox(player, camera, state.width, state.height);
        if (box) boxes.push(box);
      }
      boxes.sort((a, b) => b.depth - a.depth);
      for (const box of boxes) drawEnemyBox(box);
      state.boxOverlay = boxes;
    }

    function render(now) {
      updatePinch();
      const remaining = motionRemaining(state.motion, now);
      if (!remaining) state.motion = null;
      if (state.motion) {
        movePoses(state.motion.players, remaining);
        movePoses(state.motion.items, remaining);
      }
      ctx.setTransform(state.dpr, 0, 0, state.dpr, 0, 0);
      ctx.clearRect(0, 0, state.width, state.height);
      if (state.settings.boxes) {
        state.layout = null;
        drawBoxView();
      } else {
        state.layout = sourceLayout();
        const layout = state.layout;
        ctx.save();
        applyMapTransform(layout);
        if (layout.real) {
          ctx.globalAlpha = state.settings.highContrast ? 1 : 0.88;
          ctx.drawImage(state.mapArtwork, 0, 0);
          ctx.globalAlpha = 1;
        } else if (state.snapshot?.players.length || state.snapshot?.items.length) {
          drawSchematic(layout);
        }
        ctx.restore();
        if (state.snapshot) {
          const labels = [];
          for (const item of state.snapshot.items) drawItem(item, labels);
          for (const player of state.snapshot.players) if (visiblePlayer(player)) drawPlayer(player, labels);
          drawLabels(labels);
        }
      }
    }

    function updateZoomControl() {
      ui.zoom.value = String(state.settings.zoom);
      const value = `${ui.zoom.valueAsNumber.toFixed(1)}×`;
      if (ui.zoomValue.textContent !== value) ui.zoomValue.textContent = value;
    }

    function setZoom(value) {
      state.settings.zoom = Math.max(1, Math.min(4, Math.round(value * 10) / 10));
      updateZoomControl();
      saveSettings(); requestDraw();
    }

    function fitMap() {
      state.settings.follow = false; state.settings.rotate = false;
      state.view.panX = 0; state.view.panY = 0;
      state.settings.zoom = 1;
      applySettings(); saveSettings();
    }

    for (const [id, key] of toggles) {
      byId(id).addEventListener('change', () => {
        state.settings[key] = byId(id).checked;
        if (key === 'follow' && state.settings.follow) { state.view.panX = 0; state.view.panY = 0; }
        if (key === 'boxes' || key === 'highContrast' || key === 'reduceMotion' ||
            key === 'highRefresh' || key === 'transparentBackground') applySettings();
        if (key === 'boxes') {
          state.pointers.clear(); state.pinch = null; state.tap = null; state.boxOverlay = [];
          canvas.style.cursor = 'crosshair';
          updateStatus();
        }
        if (key === 'competitiveColors' && !rosterPanel.hidden) renderRoster(true);
        saveSettings(); requestDraw();
      });
    }
    ui.boxFov.addEventListener('input', () => {
      state.settings.boxFov = Number(ui.boxFov.value);
      ui.boxFovValue.textContent = `${state.settings.boxFov}°`;
      saveSettings(); requestDraw();
    });
    for (const key of colorKeys) {
      const input = byId(`color-${key}`);
      input.addEventListener('input', () => {
        state.settings.colors = { ...state.settings.colors, [key]: input.value };
        if (!rosterPanel.hidden) renderRoster(true);
        saveSettings(); requestDraw();
      });
    }
    ui.zoom.addEventListener('input', () => setZoom(Number(ui.zoom.value)));
    ui.range.addEventListener('input', () => {
      state.settings.maxRange = Number(ui.range.value);
      byId('range-value').textContent = state.settings.maxRange ? `${state.settings.maxRange} m` : 'Unlimited';
      saveSettings(); requestDraw();
    });
    ui.density.addEventListener('change', () => { state.settings.density = ui.density.value; applySettings(); saveSettings(); });
    byId('zoom-in').addEventListener('click', () => setZoom(state.settings.zoom + 0.1));
    byId('zoom-out').addEventListener('click', () => setZoom(state.settings.zoom - 0.1));
    byId('zoom-fit').addEventListener('click', fitMap);
    byId('reset-settings').addEventListener('click', () => {
      state.settings = { ...defaults }; state.view = { panX: 0, panY: 0 }; state.selectedId = null;
      saveSettings(); applySettings(); refreshMapOptions(); updateStatus(); renderRoster(true); updateInspector();
    });
    ui.mapSelect.addEventListener('change', () => {
      state.settings.map = ui.mapSelect.value;
      saveSettings(); applyMapChoice(Boolean(state.mapError)); updateStatus();
    });
    const hostingSections = hostingLocal ? [
      initSharing(hosting.content, 'network', '/api/lan'),
      initSharing(hosting.content, 'funnel', '/api/funnel')
    ] : [];
    function refreshHosting() {
      for (const refresh of hostingSections) void refresh();
    }
    for (const panel of [players, settings, hosting]) {
      panel.toggle.addEventListener('click', (event) => {
        if (activePanel === panel) closePanel();
        else {
          showPanel(panel);
          if (event.detail === 0) closePanelButton.focus({ preventScroll: true });
        }
      });
    }
    closePanelButton.addEventListener('click', closePanel);
    document.addEventListener('keydown', (event) => {
      if (event.key === 'Escape' && activePanel && !event.defaultPrevented) {
        event.preventDefault();
        closePanel();
      }
    });
    byId('clear-player').addEventListener('click', () => {
      selectPlayer(null);
      canvas.focus();
    });
    ui.search.addEventListener('input', () => renderRoster(true));
    ui.teamFilter.addEventListener('change', () => renderRoster(true));
    ui.sort.addEventListener('change', () => renderRoster(true));

    canvas.addEventListener('wheel', (event) => {
      if (state.settings.boxes) return;
      event.preventDefault(); setZoom(state.settings.zoom * (event.deltaY < 0 ? 1.1 : 0.9));
    }, { passive: false });

    function pinchGeometry() {
      const [first, second] = state.pointers.values();
      return { x: (first.x + second.x) / 2, y: (first.y + second.y) / 2,
        distance: Math.hypot(first.x - second.x, first.y - second.y) };
    }

    function updatePinch() {
      const pinch = state.pinch;
      if (!pinch?.pending) return;
      const { x, y, distance } = pinchGeometry();
      const oldZoom = state.settings.zoom;
      // Use the starting distance so separate finger updates cannot accumulate zoom at the limits.
      if (pinch.startDistance === 0) pinch.startDistance = distance;
      const zoom = pinch.startDistance > 0
        ? Math.max(1, Math.min(4, pinch.initialZoom * (distance / pinch.startDistance))) : oldZoom;
      const ratio = zoom / oldZoom;
      // Apply both fingers' movement together, keeping the previous midpoint anchored as the map scales.
      const anchorX = pinch.x - pinch.left - state.width / 2 - state.view.panX;
      const anchorY = pinch.y - pinch.top - state.height / 2 - state.view.panY;
      state.view.panX += x - pinch.x + anchorX * (1 - ratio);
      state.view.panY += y - pinch.y + anchorY * (1 - ratio);
      pinch.x = x;
      pinch.y = y;
      pinch.pending = false;
      if (zoom !== oldZoom) {
        state.settings.zoom = zoom;
        updateZoomControl();
      }
    }

    canvas.addEventListener('pointerdown', (event) => {
      if (state.settings.boxes) {
        if (event.button !== 0 || state.pointers.size) return;
        canvas.setPointerCapture(event.pointerId);
        const point = { x: event.clientX, y: event.clientY, type: event.pointerType };
        state.pointers.set(event.pointerId, point);
        state.tap = point;
        return;
      }
      const first = state.pointers.values().next().value;
      if (event.button !== 0 || state.pinch || (first && (first.type !== 'touch' || event.pointerType !== 'touch'))) return;
      canvas.setPointerCapture(event.pointerId);
      const point = { x: event.clientX, y: event.clientY, type: event.pointerType };
      state.pointers.set(event.pointerId, point);
      state.tap = first ? null : { x: point.x, y: point.y };
      if (first) {
        const { left, top } = canvas.getBoundingClientRect();
        const { x, y, distance } = pinchGeometry();
        state.pinch = { left, top, x, y, startDistance: distance, initialZoom: state.settings.zoom, pending: false };
      }
      canvas.style.cursor = 'grabbing';
    });
    function movePointer(event) {
      const point = state.pointers.get(event.pointerId);
      if (!point || state.settings.boxes) return;
      const { clientX: x, clientY: y } = event;
      if (x === point.x && y === point.y) return;
      if (state.pinch) {
        state.pinch.pending = true;
      } else {
        const tap = state.tap;
        const dragged = tap && Math.hypot(x - tap.x, y - tap.y) > 5;
        if (dragged) state.tap = null;
        if (tap && point.type === 'touch' && !dragged) {
          point.x = x; point.y = y;
          return;
        }
        const previous = tap && point.type === 'touch' ? tap : point;
        state.view.panX += x - previous.x;
        state.view.panY += y - previous.y;
      }
      point.x = x; point.y = y;
      requestDraw();
    }
    canvas.addEventListener('pointermove', movePointer);

    function finishPointer(event) {
      if (!state.pointers.has(event.pointerId)) return;
      if (event.type === 'pointerup') movePointer(event);
      if (state.pinch) {
        updatePinch();
        const zoomChanged = state.settings.zoom !== state.pinch.initialZoom;
        state.pinch = null;
        if (zoomChanged) saveSettings();
      }
      state.pointers.delete(event.pointerId);
      if (!state.pointers.size) canvas.style.cursor = 'crosshair';
      const tap = state.tap;
      state.tap = null;
      if (event.type !== 'pointerup' || !tap || Math.hypot(event.clientX - tap.x, event.clientY - tap.y) > 5 ||
          !state.snapshot) return;
      const rect = canvas.getBoundingClientRect();
      const point = { x: event.clientX - rect.left, y: event.clientY - rect.top };
      let selected = null;
      if (state.settings.boxes) {
        let best = Infinity;
        for (const box of state.boxOverlay) {
          if (point.x < box.left || point.x > box.right || point.y < box.top || point.y > box.bottom) continue;
          const area = (box.right - box.left) * (box.bottom - box.top);
          if (area < best) { best = area; selected = box.player.id; }
        }
      } else {
        if (!state.layout) return;
        let best = 20;
        for (const player of state.snapshot.players) {
          if (!visiblePlayer(player)) continue;
          const marker = projectWorld(state.motion?.players.get(player.id)?.position || player.position);
          const distance = Math.hypot(marker.x - point.x, marker.y - point.y);
          if (distance < best) { best = distance; selected = player.id; }
        }
      }
      selectPlayer(selected);
      if (selected !== null) {
        showPanel(players);
        detailFields[0].focus({ preventScroll: true });
        inspector.scrollIntoView({ block: 'nearest' });
      }
    }
    canvas.addEventListener('pointerup', finishPointer);
    canvas.addEventListener('pointercancel', finishPointer);
    canvas.addEventListener('lostpointercapture', finishPointer);
    canvas.addEventListener('keydown', (event) => {
      if (state.settings.boxes) {
        if (event.key === 'Escape' && !activePanel) {
          event.preventDefault(); selectPlayer(null);
        }
        return;
      }
      if (['+', '=', '-', '0', 'r', 'R', 'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight'].includes(event.key)) event.preventDefault();
      if (event.key === '+' || event.key === '=') setZoom(state.settings.zoom + 0.1);
      else if (event.key === '-') setZoom(state.settings.zoom - 0.1);
      else if (event.key === '0') fitMap();
      else if (event.key.toLowerCase() === 'r') { state.settings.rotate = !state.settings.rotate; byId('rotate-map').checked = state.settings.rotate; saveSettings(); requestDraw(); }
      else if (event.key === 'Escape' && !activePanel) {
        event.preventDefault();
        selectPlayer(null);
      }
      else if (event.key.startsWith('Arrow')) {
        if (event.key === 'ArrowUp') state.view.panY += 30;
        if (event.key === 'ArrowDown') state.view.panY -= 30;
        if (event.key === 'ArrowLeft') state.view.panX += 30;
        if (event.key === 'ArrowRight') state.view.panX -= 30;
        requestDraw();
      }
    });

    function artworkBounds(bitmap, context) {
      const { width, height } = bitmap;
      const pixels = context.getImageData(0, 0, width, height).data;
      let left = width, top = height, right = -1, bottom = -1;
      for (let y = 0; y < height; ++y) {
        for (let x = 0; x < width; ++x) {
          if (pixels[(y * width + x) * 4 + 3] < 24) continue;
          left = Math.min(left, x);
          right = Math.max(right, x);
          top = Math.min(top, y);
          bottom = Math.max(bottom, y);
        }
      }
      return right > left && bottom > top
        ? { x: left, y: top, width: right - left + 1, height: bottom - top + 1 } : null;
    }

    async function loadMap(key) {
      const generation = ++state.mapGeneration;
      state.map = null;
      state.mapArtwork = null;
      state.mapBounds = null;
      state.mapError = '';
      updateStatus();
      requestDraw();
      if (!key) return;
      const query = `?map=${encodeURIComponent(key)}`;
      try {
        const response = await fetch(`/api/map${query}`, { cache: 'no-store' });
        if (generation !== state.mapGeneration) return;
        if (response.status === 404) {
          state.mapError = `No calibrated map for ${mapLabel(key)}. Showing relative positions.`;
          updateStatus();
          return;
        }
        if (!response.ok) throw new Error('Map unavailable');
        const map = await response.json();
        if (generation !== state.mapGeneration) return;
        if (!Number.isFinite(map.positionX) || !Number.isFinite(map.positionY) ||
            !Number.isFinite(map.scale) || map.scale <= 0) throw new Error('Invalid map calibration');
        const image = new Image();
        image.src = `/api/map/image${query}`;
        await image.decode();
        if (generation !== state.mapGeneration) return;
        let artwork = image;
        if (map.image?.endsWith('.svg')) {
          const bitmap = document.createElement('canvas');
          bitmap.width = image.naturalWidth;
          bitmap.height = image.naturalHeight;
          const context = bitmap.getContext('2d');
          context.drawImage(image, 0, 0);
          state.mapBounds = artworkBounds(bitmap, context);
          artwork = bitmap;
        }
        state.map = map;
        state.mapArtwork = artwork;
        updateStatus();
        requestDraw();
      } catch (_) {
        if (generation !== state.mapGeneration) return;
        state.mapError = 'Map image unavailable. Showing relative positions.';
        updateStatus();
      }
    }

    let stream;
    let reconnectTimer;
    function connect() {
      stream = new EventSource('/api/stream');
      stream.onopen = () => {
        state.connected = true;
        state.lastSequence = null;
        state.streamOpenedAt = performance.now();
        state.initialSnapshotAge = 0;
        state.mapReport = null;
        updateStatus();
        void loadMapCatalog();
        refreshHosting();
      };
      stream.onerror = () => {
        state.connected = false;
        state.motion = null;
        requestDraw();
        state.attempted = true;
        updateStatus();
        if (stream.readyState === EventSource.CLOSED) {
          clearTimeout(reconnectTimer);
          reconnectTimer = setTimeout(connect, 2000);
        }
      };
      stream.addEventListener('snapshot-age', (event) => {
        const age = Number(event.data);
        if (state.lastSequence === null && Number.isSafeInteger(age) && age >= 0) state.initialSnapshotAge = age;
      });
      stream.addEventListener('map-source', (event) => {
        const report = event.data;
        if (!Object.hasOwn(mapSourceNotes, report) &&
            !(report.startsWith('map ') && validMapKey(report.slice(4)))) return;
        const previous = detectedMap();
        state.mapReport = report;
        if (state.lastSequence === null || state.snapshot.source === 'demo') return;
        if (previous !== detectedMap()) {
          state.selectedId = null;
          state.motion = null;
          if (!rosterPanel.hidden) renderRoster(true);
          updateInspector();
          requestDraw();
        }
        applyMapChoice();
        updateStatus();
      });
      stream.addEventListener('radar', (event) => {
        try { acceptSnapshot(JSON.parse(event.data)); } catch (_) { /* retain last valid snapshot */ }
      });
    }

    reducedMotion.addEventListener('change', () => {
      if (reducedMotion.matches) {
        state.motion = null;
        requestDraw();
      }
    });
    applySettings();
    refreshMapOptions();
    updateStatus();
    resize();
    new ResizeObserver(resize).observe(canvas);
    connect();
    setInterval(updateStatus, 500);
    window.addEventListener('pagehide', () => {
      clearTimeout(reconnectTimer);
      stream.close();
      state.connected = false;
    });
    window.addEventListener('pageshow', (event) => {
      if (event.persisted) {
        updateStatus();
        connect();
      }
    });
  }

  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', init, { once: true });
  else init();
})();
