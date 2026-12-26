(() => {
  'use strict';

  const WALLPAPER_FILTERS = ['全部', '动态', '静态', '猫咪', '风景', '科幻', '治愈', '简约', '收藏', '最近使用'];
  const WIDGET_FILTERS = ['全部', '时钟', '天气', '效率', '信息', '系统', '娱乐', '桌面宠物'];
  const WIDGET_PRESETS = [
    { id: 'glass-clock', title: '磨砂玻璃时钟', desc: '简洁现代时间与日期卡片' },
    { id: 'today-tasks', title: '今日待办', desc: '实时读取本地待办任务列表' },
    { id: 'weather-glass', title: '磨砂玻璃天气', desc: '当前温度与天气状态卡片' },
    { id: 'calendar', title: '月历视图', desc: '清爽高亮今日日期的月历' },
    { id: 'battery', title: '电量状态', desc: '电源与笔记本电池电量指示' },
    { id: 'system', title: '系统监控', desc: 'CPU / 内存占用实时仪表' },
    { id: 'pet', title: '桌面宠物', desc: '轻量互动桌面小伙伴' },
    { id: 'music', title: '正在播放', desc: '媒体播放信息与进度卡片' },
    { id: 'stock', title: '行情卡片', desc: '关注标的报价速览' },
    { id: 'web', title: '网页组件', desc: '嵌入自定义 HTTPS 小工具' },
    { id: 'video', title: '视频组件', desc: '循环展示短视频装饰卡片' },
    { id: 'auto', title: '自动轮换下一个', desc: '快速添加下一个可用预设' },
  ];

  const state = {
    tab: 'wallpapers',
    themeMode: 'dark',
    resolvedDark: true,
    wallpaperEnabled: true,
    monitors: [],
    wallpapers: [],
    widgets: [],
    wallpaperFilter: 0,
    widgetFilter: 0,
    wallpaperQuery: '',
    widgetQuery: '',
    selectedWallpaperId: '',
    selectedMonitorId: '',
    inspectorOpen: false,
    perf: null,
    diagnostics: '',
    aiProfiles: [],
    selectedAiId: '',
    aiProbedModels: [],
    aiRevealedKey: '',
    skillDomain: 'wallpaper',
    skillData: { prompt: '', install: '', spec: '' },
    logs: [],
    logsPath: '',
    logLevel: 'ALL',
    logQuery: '',
    confirmHandler: null,
  };

  let rpcSeq = 1;
  const pendingRpc = new Map();

  const $ = (id) => document.getElementById(id);
  const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

  function hasHost() {
    return !!(window.chrome && window.chrome.webview && window.chrome.webview.postMessage);
  }

  function rpc(action, payload = {}, timeoutMs = 45000) {
    if (!hasHost()) return Promise.reject(new Error('Host bridge unavailable'));
    const id = rpcSeq++;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        pendingRpc.delete(id);
        reject(new Error('请求超时: ' + action));
      }, timeoutMs);
      pendingRpc.set(id, { resolve, reject, timer });
      window.chrome.webview.postMessage(Object.assign({ id, action }, payload));
    });
  }

  if (hasHost()) {
    window.chrome.webview.addEventListener('message', (event) => {
      const msg = event.data;
      if (!msg || typeof msg !== 'object') return;
      if (msg.type === 'response') {
        const entry = pendingRpc.get(msg.id);
        if (!entry) return;
        clearTimeout(entry.timer);
        pendingRpc.delete(msg.id);
        if (msg.ok) entry.resolve(msg.data);
        else entry.reject(new Error(msg.error || '操作失败'));
        return;
      }
      if (msg.type === 'event') {
        handleHostEvent(msg.name, msg.data);
      }
    });
  }

  function handleHostEvent(name, data) {
    if (name === 'themeChanged' && data) {
      applyTheme(data.themeMode || state.themeMode, !!data.resolvedDark);
      return;
    }
    if (name === 'toast' && data && data.message) {
      toast(data.message, data.kind || 'info');
      return;
    }
    if (name === 'stateChanged') {
      loadBootstrap();
    }
  }

  function toast(message, kind = 'info') {
    const stack = $('toastStack');
    const el = document.createElement('div');
    el.className = 'toast' + (kind === 'ok' ? ' ok' : kind === 'err' ? ' err' : '');
    el.textContent = message;
    stack.appendChild(el);
    setTimeout(() => {
      el.style.opacity = '0';
      el.style.transform = 'translateY(6px)';
      el.style.transition = 'opacity 180ms ease, transform 180ms ease';
      setTimeout(() => el.remove(), 200);
    }, 3200);
  }

  function openConfirm(title, message, onConfirm) {
    $('confirmTitle').textContent = title;
    $('confirmMessage').textContent = message;
    state.confirmHandler = onConfirm;
    $('confirmModal').hidden = false;
  }

  function closeModal(id) {
    const el = $(id);
    if (el) el.hidden = true;
    if (id === 'confirmModal') state.confirmHandler = null;
  }

  function applyTheme(mode, resolvedDark) {
    state.themeMode = mode || 'dark';
    state.resolvedDark = !!resolvedDark;
    document.documentElement.setAttribute('data-theme', state.resolvedDark ? 'dark' : 'light');
    document.querySelectorAll('.theme-btn').forEach((btn) => {
      btn.classList.toggle('active', btn.dataset.themeChoice === state.themeMode);
    });
  }

  function switchTab(tab) {
    state.tab = tab;
    document.querySelectorAll('.nav-item').forEach((btn) => {
      btn.classList.toggle('active', btn.dataset.tab === tab);
    });
    document.querySelectorAll('.view').forEach((view) => {
      view.classList.toggle('active', view.id === 'view-' + tab);
    });
    $('importMenu').hidden = true;
    if (tab === 'widgets') refreshWidgets();
    else if (tab === 'performance') renderPerformance();
    else if (tab === 'ai') loadAiProfiles();
    else if (tab === 'skills') loadSkills();
    else if (tab === 'logs') loadLogs();
  }

  function matchesWallpaperFilter(item, filterIndex) {
    if (filterIndex <= 0) return true;
    const text = `${item.title || ''} ${item.description || ''} ${item.id || ''} ${item.source || ''}`.toLowerCase();
    const any = (words) => words.some((w) => text.includes(w));
    switch (filterIndex) {
      case 1: return item.kind === 'scene' || item.kind === 'video' || item.kind === 'web';
      case 2: return item.kind === 'image';
      case 3: return any(['猫', '喵', 'whale', 'cat']);
      case 4: return any(['风景', '自然', '山', '湖', '海', '月', '云', '樱', 'forest', 'lake', 'moon']);
      case 5: return any(['科幻', '未来', '霓虹', '赛博', 'neon', 'cyber', 'future']);
      case 6: return any(['治愈', '云', '猫', '喵', '花', '月', '樱', 'soft', 'healing']);
      case 7: return any(['简约', '极简', 'minimal', 'simple']) || item.kind === 'image';
      case 8: return !!item.favorite;
      case 9: return (item.lastUsed || 0) > 0;
      default: return true;
    }
  }

  function matchesWidgetFilter(item, filterIndex) {
    if (filterIndex <= 0) return true;
    const text = `${item.title || ''} ${item.source || ''} ${item.id || ''}`.toLowerCase();
    const any = (words) => words.some((w) => text.includes(w));
    switch (filterIndex) {
      case 1: return any(['时钟', 'clock', 'time']);
      case 2: return any(['天气', 'weather', 'forecast']);
      case 3: return any(['待办', 'todo', 'task', '效率', 'productivity']);
      case 4: return any(['信息', '股票', 'stock', '行情', 'calendar', '日历']);
      case 5: return any(['系统', 'cpu', 'gpu', 'memory', '内存', '监控']);
      case 6: return any(['音乐', 'music', 'player', '娱乐', 'media']);
      case 7: return any(['宠物', 'pet', '猫', 'cat', '喵']);
      default: return true;
    }
  }

  function renderRuntimePill() {
    const dot = $('runtimeDot');
    const label = $('runtimeLabel');
    const hint = $('runtimeHint');
    if (state.wallpaperEnabled) {
      dot.className = 'status-dot running';
      label.textContent = '动态壁纸运行中';
      hint.textContent = '点击停止壁纸';
    } else {
      dot.className = 'status-dot';
      label.textContent = '壁纸已停止';
      hint.textContent = '点击恢复壁纸';
    }
  }

  function renderMonitorSelects() {
    const sel = $('inspectorMonitor');
    const prev = state.selectedMonitorId;
    sel.innerHTML = '';
    const globalOpt = document.createElement('option');
    globalOpt.value = '';
    globalOpt.textContent = '全局 / 当前布局';
    sel.appendChild(globalOpt);
    for (const m of state.monitors) {
      const opt = document.createElement('option');
      opt.value = m.id;
      opt.textContent = (m.primary ? '主屏 · ' : '显示器 · ') + (m.name || '未命名显示器');
      sel.appendChild(opt);
    }
    sel.value = prev;
    if (sel.value !== prev) sel.value = '';
  }

  function filteredWallpapers() {
    const q = state.wallpaperQuery.trim().toLowerCase();
    let list = state.wallpapers.filter((item) => {
      if (!matchesWallpaperFilter(item, state.wallpaperFilter)) return false;
      if (!q) return true;
      return `${item.title || ''} ${item.description || ''} ${item.id || ''}`.toLowerCase().includes(q);
    });
    if (state.wallpaperFilter === 9) {
      list = [...list].sort((a, b) => (b.lastUsed || 0) - (a.lastUsed || 0));
    }
    return list;
  }

  function renderWallpaperChips() {
    const bar = $('wallpaperChips');
    bar.innerHTML = '';
    WALLPAPER_FILTERS.forEach((label, idx) => {
      const count = state.wallpapers.filter((w) => matchesWallpaperFilter(w, idx)).length;
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'chip' + (state.wallpaperFilter === idx ? ' active' : '');
      btn.innerHTML = `${esc(label)}<span class="chip-count">${count}</span>`;
      btn.addEventListener('click', () => {
        state.wallpaperFilter = idx;
        renderWallpaperChips();
        renderWallpapers();
      });
      bar.appendChild(btn);
    });
  }

  function kindBadgeLabel(kind) {
    if (kind === 'video') return '视频';
    if (kind === 'web') return 'Web';
    if (kind === 'scene') return 'Scene';
    if (kind === 'image') return '图片';
    return '桌面';
  }

  function renderWallpapers() {
    $('navWallpaperCount').textContent = String(state.wallpapers.length);
    $('wallpaperSubtitle').textContent = `共 ${state.wallpapers.length} 项 · 支持直接拖入图片、视频或 .wdwall 包`;

    const list = filteredWallpapers();
    const grid = $('wallpaperGrid');
    const empty = $('wallpaperEmpty');
    grid.innerHTML = '';

    if (list.length === 0) {
      empty.hidden = false;
      if (state.wallpapers.length === 0) {
        $('wallpaperEmptyTitle').textContent = '壁纸库还是空的';
        $('wallpaperEmptyDesc').textContent = '点击右上角「导入」添加图片、视频或 .wdwall 动态壁纸包，或者直接把文件拖进窗口。';
      } else if (state.wallpaperQuery.trim()) {
        $('wallpaperEmptyTitle').textContent = `没有匹配「${state.wallpaperQuery.trim()}」的壁纸`;
        $('wallpaperEmptyDesc').textContent = '换个关键词，或者点击搜索框右侧 × 清空筛选。';
      } else {
        $('wallpaperEmptyTitle').textContent = '当前分类下暂无壁纸';
        $('wallpaperEmptyDesc').textContent = '点上方「全部」即可查看壁纸库里的所有内容。';
      }
      return;
    }
    empty.hidden = true;

    for (const item of list) {
      const card = document.createElement('article');
      card.className = 'wp-card' + (item.id === state.selectedWallpaperId ? ' selected' : '');
      const thumbHtml = item.thumbUrl
        ? `<img src="${esc(item.thumbUrl)}" alt="${esc(item.title)}" loading="lazy" />`
        : `<div class="wp-thumb-fallback kind-${esc(item.kind)}"><span>${esc(kindBadgeLabel(item.kind))}</span></div>`;
      card.innerHTML = `
        <div class="wp-thumb">
          ${thumbHtml}
          <div class="wp-badges">
            <span class="badge">${esc(kindBadgeLabel(item.kind))}</span>
            <span>
              ${item.active ? '<span class="badge badge-active">使用中</span> ' : ''}
              ${item.missing ? '<span class="badge badge-warn">不可用</span> ' : ''}
              ${item.favorite ? '<span class="badge badge-fav">★</span>' : ''}
            </span>
          </div>
          <div class="wp-hover-actions">
            ${item.missing ? '' : '<button type="button" class="hover-pill primary" data-act="apply">应用</button>'}
            <button type="button" class="hover-pill" data-act="fav">${item.favorite ? '取消收藏' : '收藏'}</button>
          </div>
        </div>
        <div class="wp-meta">
          <div class="wp-title">${esc(item.title)}</div>
          <div class="wp-sub">${esc(item.description || kindBadgeLabel(item.kind))}${item.missing ? ' · 文件已缺失' : ''}</div>
        </div>
      `;

      card.addEventListener('click', (e) => {
        const btn = e.target.closest('button[data-act]');
        if (btn) {
          e.stopPropagation();
          state.selectedWallpaperId = item.id;
          if (btn.dataset.act === 'apply') applyWallpaper(item.id);
          else if (btn.dataset.act === 'fav') toggleFavorite(item.id);
          return;
        }
        state.selectedWallpaperId = item.id;
        state.inspectorOpen = true;
        renderWallpapers();
        renderInspector();
      });

      card.addEventListener('dblclick', () => {
        state.selectedWallpaperId = item.id;
        applyWallpaper(item.id);
      });

      grid.appendChild(card);
    }

    renderInspector();
  }

  function renderInspector() {
    const panel = $('wallpaperInspector');
    const item = state.wallpapers.find((w) => w.id === state.selectedWallpaperId);
    if (!state.inspectorOpen || !item) {
      panel.hidden = true;
      return;
    }
    panel.hidden = false;
    $('inspectorPreview').innerHTML = item.thumbUrl
      ? `<img src="${esc(item.thumbUrl)}" alt="${esc(item.title)}" />`
      : `<div class="wp-thumb-fallback kind-${esc(item.kind)}"><span>${esc(kindBadgeLabel(item.kind))}</span></div>`;
    $('inspectorTitle').textContent = item.title;
    $('inspectorFavBtn').classList.toggle('active', !!item.favorite);
    $('inspectorFavBtn').title = item.favorite ? '取消收藏' : '收藏';

    const badges = $('inspectorBadges');
    badges.innerHTML = `<span class="inspector-badge-light">${esc(kindBadgeLabel(item.kind))}</span>`;
    if (item.active) badges.innerHTML += `<span class="badge badge-active">当前使用中</span>`;
    if (item.favorite) badges.innerHTML += `<span class="badge badge-fav">已收藏</span>`;

    const warn = $('inspectorWarning');
    if (item.missing) {
      warn.hidden = false;
      warn.textContent = '源文件路径已不存在，请移出库后重新导入。';
    } else {
      warn.hidden = true;
    }

    $('inspectorApplyBtn').disabled = !!item.missing;
    $('inspectorParamsBtn').hidden = item.kind !== 'web';
    $('inspectorOpenFolderBtn').disabled = !item.source || item.kind === 'scene';

    if (state.perf) {
      $('quickLayoutSelect').value = state.perf.layout || 'span';
      $('quickScaleSelect').value = state.perf.scale || 'cover';
      $('quickFpsSelect').value = String(state.perf.fpsCap || 30);
    }
  }

  function renderWidgetChips() {
    const bar = $('widgetChips');
    bar.innerHTML = '';
    WIDGET_FILTERS.forEach((label, idx) => {
      const count = state.widgets.filter((w) => matchesWidgetFilter(w, idx)).length;
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'chip' + (state.widgetFilter === idx ? ' active' : '');
      btn.innerHTML = `${esc(label)}<span class="chip-count">${count}</span>`;
      btn.addEventListener('click', () => {
        state.widgetFilter = idx;
        renderWidgetChips();
        renderWidgets();
      });
      bar.appendChild(btn);
    });
  }

  function renderWidgets() {
    $('navWidgetCount').textContent = String(state.widgets.length);
    const q = state.widgetQuery.trim().toLowerCase();
    const list = state.widgets.filter((item) => {
      if (!matchesWidgetFilter(item, state.widgetFilter)) return false;
      if (!q) return true;
      return `${item.title || ''} ${item.source || ''} ${item.id || ''}`.toLowerCase().includes(q);
    });
    const grid = $('widgetGrid');
    const empty = $('widgetEmpty');
    grid.innerHTML = '';
    if (list.length === 0) {
      empty.hidden = false;
      return;
    }
    empty.hidden = true;

    for (const w of list) {
      const card = document.createElement('article');
      card.className = 'wp-card';
      const dotClass = !w.enabled ? '' : w.healthy ? 'ok' : 'warn';
      const preview = w.thumbUrl
        ? `<img src="${esc(w.thumbUrl)}" alt="${esc(w.title)}" loading="lazy" />`
        : `<span style="color:var(--text-muted);font-weight:600">${esc(w.kind === 'content' ? '自定义组件' : '原生组件')}</span>`;
      card.innerHTML = `
        <div class="wg-thumb">${preview}</div>
        <div class="wg-footer">
          <div class="wg-info">
            <div class="wp-title">${esc(w.title)}</div>
            <div class="wg-status"><span class="wg-status-dot ${dotClass}"></span><span>${esc(w.statusText || (w.enabled ? '已启用' : '已停用'))} · ${esc(w.monitor || '主显示器')}</span></div>
          </div>
          <label class="switch" title="${w.enabled ? '停用' : '启用'}">
            <input type="checkbox" data-act="toggle" ${w.enabled ? 'checked' : ''} />
            <span class="slider"></span>
          </label>
        </div>
        <div class="wg-actions">
          <button type="button" class="btn btn-secondary btn-sm" style="flex:1" data-act="config" ${w.hasSettings ? '' : 'disabled'}>设置</button>
          <button type="button" class="btn btn-danger-soft btn-sm" data-act="remove">删除</button>
        </div>
      `;
      card.querySelector('[data-act="toggle"]').addEventListener('change', (e) => toggleWidget(w.id, e.target.checked));
      card.querySelector('[data-act="config"]').addEventListener('click', () => configureWidget(w.id));
      card.querySelector('[data-act="remove"]').addEventListener('click', () => {
        openConfirm('删除小组件', `确定删除小组件「${w.title}」吗？`, () => removeWidget(w.id));
      });
      grid.appendChild(card);
    }
  }

  function renderPerformance() {
    if (!state.perf) return;
    const p = state.perf;
    $('perfFullscreen').value = p.fullscreenAction || 'pause';
    $('perfFocused').value = p.focusedAction || 'normal';
    $('perfGameRunning').value = p.gameRunningAction || 'pause';
    $('perfMaximized').value = p.maximizedAction || 'throttle';
    $('perfBattery').value = p.batterySaverAction || 'throttle';
    $('perfRemote').value = p.remoteSessionAction || 'throttle';
    $('perfLocked').value = p.lockedSessionAction || 'stop';
    $('perfIdle').value = p.idleAction || 'throttle';
    $('perfIdleSeconds').value = String(p.idleThresholdSeconds || 120);
    $('perfPerMonitor').checked = !!p.perMonitorPolicy;
    $('perfFpsCap').value = String(p.fpsCap || 30);
    $('perfThrottleFps').value = String(p.throttleFps || 15);
    $('perfLayout').value = p.layout || 'span';
    $('perfScale').value = p.scale || 'cover';
    $('perfOtherAudio').value = p.otherAppAudioAction || 'mute';
    $('perfVideoLoop').checked = !!p.videoLoop;
    $('perfVideoMute').checked = !!p.videoMuted;
    const volPct = Math.round((Number(p.videoVolume) || 0) * 100);
    $('perfVideoVolume').value = String(volPct);
    $('perfVolumeText').textContent = `${volPct}%`;
    $('perfSyncAccent').checked = !!p.syncWindowsAccent;

    const rate = Number(p.videoRate) || 1;
    document.querySelectorAll('#perfRatePills button').forEach((btn) => {
      btn.classList.toggle('active', Math.abs(Number(btn.dataset.rate) - rate) < 0.15);
    });

    const fx = Number(p.focalX ?? 0.5);
    const fy = Number(p.focalY ?? 0.5);
    document.querySelectorAll('#focalGrid button').forEach((btn) => {
      const bx = Number(btn.dataset.fx);
      const by = Number(btn.dataset.fy);
      btn.classList.toggle('active', Math.abs(bx - fx) < 0.25 && Math.abs(by - fy) < 0.25);
    });

    $('perfDiagnosticsText').textContent = state.diagnostics || '运行时正常。';
  }

  function gatherPerformanceForm() {
    const activeRateBtn = document.querySelector('#perfRatePills button.active');
    const activeFocalBtn = document.querySelector('#focalGrid button.active');
    return {
      fullscreenAction: $('perfFullscreen').value,
      focusedAction: $('perfFocused').value,
      gameRunningAction: $('perfGameRunning').value,
      maximizedAction: $('perfMaximized').value,
      batterySaverAction: $('perfBattery').value,
      remoteSessionAction: $('perfRemote').value,
      lockedSessionAction: $('perfLocked').value,
      idleAction: $('perfIdle').value,
      idleThresholdSeconds: Number($('perfIdleSeconds').value) || 120,
      perMonitorPolicy: $('perfPerMonitor').checked,
      fpsCap: Number($('perfFpsCap').value) || 30,
      throttleFps: Number($('perfThrottleFps').value) || 15,
      layout: $('perfLayout').value,
      scale: $('perfScale').value,
      focalX: activeFocalBtn ? Number(activeFocalBtn.dataset.fx) : 0.5,
      focalY: activeFocalBtn ? Number(activeFocalBtn.dataset.fy) : 0.5,
      otherAppAudioAction: $('perfOtherAudio').value,
      videoLoop: $('perfVideoLoop').checked,
      videoMuted: $('perfVideoMute').checked,
      videoVolume: (Number($('perfVideoVolume').value) || 0) / 100,
      videoRate: activeRateBtn ? Number(activeRateBtn.dataset.rate) : 1.0,
      syncWindowsAccent: $('perfSyncAccent').checked,
    };
  }

  function renderAiList() {
    const pane = $('aiProfileList');
    pane.innerHTML = '';
    if (state.aiProfiles.length === 0) {
      pane.innerHTML = '<div style="padding:18px 8px;color:var(--text-muted);text-align:center;font-size:12px">还没有配置<br/>点右上角「＋ 新增配置」</div>';
      return;
    }
    const firstConfigured = state.aiProfiles.find((p) => p.configured);
    for (const p of state.aiProfiles) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'ai-profile-item' + (p.id === state.selectedAiId ? ' active' : '');
      const isDefault = firstConfigured && firstConfigured.id === p.id;
      btn.innerHTML = `
        <div class="ai-item-top">
          <span class="ai-item-name">${esc(p.name || '未命名配置')}</span>
          ${isDefault ? '<span class="ai-default-tag">默认</span>' : ''}
        </div>
        <div class="ai-item-model">${esc(p.model || '未填写模型')}</div>
      `;
      btn.addEventListener('click', () => {
        state.selectedAiId = p.id;
        state.aiProbedModels = [];
        state.aiRevealedKey = '';
        renderAiList();
        fillAiForm(p);
      });
      pane.appendChild(btn);
    }
  }

  function setAiStatus(text, kind = '') {
    const el = $('aiStatusBanner');
    el.textContent = text;
    el.className = 'ai-status' + (kind ? ' ' + kind : '');
  }

  function fillAiForm(p) {
    const has = !!p;
    ['aiName', 'aiServiceType', 'aiBaseUrl', 'aiApiKey', 'aiModel', 'aiImageBaseUrl', 'aiImageModel', 'aiImageApiKey',
      'aiRevealKeyBtn', 'aiCopyKeyBtn', 'aiProbeModelsBtn', 'aiTestBtn', 'aiSaveBtn', 'aiDeleteBtn'].forEach((id) => {
      $(id).disabled = !has;
    });
    if (!has) {
      $('aiName').value = '';
      $('aiBaseUrl').value = '';
      $('aiApiKey').value = '';
      $('aiModel').value = '';
      $('aiImageBaseUrl').value = '';
      $('aiImageModel').value = '';
      $('aiImageApiKey').value = '';
      $('aiModelChips').innerHTML = '';
      setAiStatus('点击右上角「＋ 新增配置」开始配置 AI 模型。');
      return;
    }
    $('aiName').value = p.name || '';
    $('aiServiceType').value = p.serviceType || 'OpenAI Compatible';
    $('aiBaseUrl').value = p.baseUrl || '';
    $('aiApiKey').type = 'password';
    $('aiRevealKeyBtn').textContent = '显示';
    $('aiApiKey').value = p.hasKey ? '************************' : '';
    $('aiModel').value = p.model || '';
    $('aiImageBaseUrl').value = p.imageBaseUrl || '';
    $('aiImageModel').value = p.imageModel || '';
    $('aiImageApiKey').value = p.hasImageKey ? '************************' : '';
    renderAiModelChips();
    setAiStatus(p.lastMessage || '配置已加载。', p.lastMessage ? (p.lastOk ? 'ok' : 'err') : '');
  }

  function renderAiModelChips() {
    const box = $('aiModelChips');
    box.innerHTML = '';
    state.aiProbedModels.slice(0, 24).forEach((m) => {
      const chip = document.createElement('button');
      chip.type = 'button';
      chip.className = 'model-chip';
      chip.textContent = m;
      chip.addEventListener('click', () => {
        $('aiModel').value = m;
      });
      box.appendChild(chip);
    });
  }

  function renderLogs() {
    const viewer = $('logsViewer');
    const q = state.logQuery.trim().toLowerCase();
    const lines = state.logs.filter((line) => {
      if (state.logLevel !== 'ALL' && !line.includes(`[${state.logLevel}`)) return false;
      if (q && !line.toLowerCase().includes(q)) return false;
      return true;
    });
    if (lines.length === 0) {
      viewer.innerHTML = '<div class="log-line">暂无匹配的日志条目。</div>';
      return;
    }
    const frag = document.createDocumentFragment();
    for (const line of lines) {
      const div = document.createElement('div');
      div.className = 'log-line' + (line.includes('[ERROR]') ? ' error' : line.includes('[WARN') ? ' warn' : line.includes('[INFO') ? ' info' : '');
      div.textContent = line;
      frag.appendChild(div);
    }
    viewer.innerHTML = '';
    viewer.appendChild(frag);
    viewer.scrollTop = viewer.scrollHeight;
  }

  /* Actions */
  async function loadBootstrap() {
    try {
      const data = await rpc('getBootstrapState');
      applyTheme(data.themeMode, data.resolvedDark);
      if (data.version) $('appVersion').textContent = 'v' + data.version;
      state.wallpaperEnabled = !!data.wallpaperEnabled;
      state.monitors = data.monitors || [];
      state.wallpapers = data.wallpapers || [];
      state.widgets = data.widgets || [];
      state.perf = data.performance || state.perf;
      state.diagnostics = data.diagnostics || '';
      if (!state.selectedWallpaperId && state.wallpapers.length > 0) {
        state.selectedWallpaperId = state.wallpapers[0].id;
      }
      renderRuntimePill();
      renderMonitorSelects();
      renderWallpaperChips();
      renderWallpapers();
      renderWidgetChips();
      renderWidgets();
      renderPerformance();
    } catch (err) {
      toast(err.message || '加载状态失败', 'err');
    }
  }

  async function applyWallpaper(id) {
    try {
      const res = await rpc('applyWallpaper', { id, monitorId: state.selectedMonitorId });
      toast(res.message || '已应用到桌面', 'ok');
      await loadBootstrap();
    } catch (err) {
      toast(err.message || '应用壁纸失败', 'err');
    }
  }

  async function toggleFavorite(id) {
    try {
      await rpc('toggleFavorite', { id });
      await loadBootstrap();
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function removeWallpaper(id) {
    try {
      await rpc('removeWallpaper', { id });
      if (state.selectedWallpaperId === id) {
        state.selectedWallpaperId = '';
        state.inspectorOpen = false;
      }
      toast('已从壁纸库移出', 'ok');
      await loadBootstrap();
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function toggleWallpaperEnabled() {
    try {
      const res = await rpc('toggleWallpaperEnabled');
      state.wallpaperEnabled = !!res.enabled;
      renderRuntimePill();
      toast(res.message || (state.wallpaperEnabled ? '壁纸已恢复' : '壁纸已停止'), 'ok');
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function refreshWidgets() {
    try {
      const data = await rpc('refreshWidgets');
      state.widgets = data.widgets || [];
      renderWidgetChips();
      renderWidgets();
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function toggleWidget(id, enabled) {
    try {
      await rpc('toggleWidget', { id, enabled });
      await refreshWidgets();
    } catch (err) {
      toast(err.message, 'err');
      await refreshWidgets();
    }
  }

  async function configureWidget(id) {
    try {
      await rpc('configureWidget', { id });
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function removeWidget(id) {
    try {
      await rpc('removeWidget', { id });
      toast('已删除小组件', 'ok');
      await refreshWidgets();
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function savePerformance(patch) {
    try {
      const payload = patch ? Object.assign(gatherPerformanceForm(), patch) : gatherPerformanceForm();
      const res = await rpc('savePerformanceSettings', payload);
      state.perf = res.performance || payload;
      state.diagnostics = res.diagnostics || state.diagnostics;
      renderPerformance();
      renderInspector();
      toast('性能与显示设置已保存并生效', 'ok');
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function loadAiProfiles() {
    try {
      const data = await rpc('listAiProfiles');
      state.aiProfiles = data.profiles || [];
      if (!state.selectedAiId || !state.aiProfiles.some((p) => p.id === state.selectedAiId)) {
        state.selectedAiId = state.aiProfiles.length > 0 ? state.aiProfiles[0].id : '';
      }
      renderAiList();
      fillAiForm(state.aiProfiles.find((p) => p.id === state.selectedAiId) || null);
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function loadSkills() {
    try {
      const data = await rpc('getSkillsContent', { domain: state.skillDomain });
      state.skillData = data;
      $('skillPromptBox').textContent = data.prompt || '';
      $('skillInstallBox').textContent = data.install || '';
      $('skillSpecBox').textContent = data.spec || '';
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function loadLogs() {
    try {
      const data = await rpc('getLogs');
      state.logs = data.lines || [];
      state.logsPath = data.path || 'desktop-debug.log';
      $('logsPathText').textContent = state.logsPath;
      renderLogs();
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  async function copyText(text, label) {
    try {
      await rpc('copyText', { text });
      toast(label || '已复制到剪贴板', 'ok');
    } catch (err) {
      toast(err.message, 'err');
    }
  }

  function initPresets() {
    const grid = $('widgetPresetGrid');
    grid.innerHTML = '';
    for (const p of WIDGET_PRESETS) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'preset-card';
      btn.innerHTML = `<strong>${esc(p.title)}</strong><span>${esc(p.desc)}</span>`;
      btn.addEventListener('click', async () => {
        closeModal('widgetPresetModal');
        try {
          const res = await rpc('createWidgetPreset', { preset: p.id });
          toast(res.message || '已创建桌面小组件', 'ok');
          await refreshWidgets();
        } catch (err) {
          toast(err.message, 'err');
        }
      });
      grid.appendChild(btn);
    }
  }

  function wireEvents() {
    document.querySelectorAll('.nav-item').forEach((btn) => {
      btn.addEventListener('click', () => switchTab(btn.dataset.tab));
    });

    $('runtimeToggleBtn').addEventListener('click', toggleWallpaperEnabled);
    $('openAutomationBtn').addEventListener('click', () => rpc('openAutomation').catch((e) => toast(e.message, 'err')));
    $('perfAutomationBtn').addEventListener('click', () => rpc('openAutomation').catch((e) => toast(e.message, 'err')));

    document.querySelectorAll('.theme-btn').forEach((btn) => {
      btn.addEventListener('click', async () => {
        try {
          const res = await rpc('setThemeMode', { mode: btn.dataset.themeChoice });
          applyTheme(res.themeMode, res.resolvedDark);
        } catch (err) {
          toast(err.message, 'err');
        }
      });
    });

    // Wallpaper header & search
    $('wallpaperSearch').addEventListener('input', (e) => {
      state.wallpaperQuery = e.target.value;
      $('wallpaperSearchClear').hidden = !state.wallpaperQuery;
      renderWallpapers();
    });
    $('wallpaperSearchClear').addEventListener('click', () => {
      state.wallpaperQuery = '';
      $('wallpaperSearch').value = '';
      $('wallpaperSearchClear').hidden = true;
      renderWallpapers();
    });

    $('importMenuBtn').addEventListener('click', (e) => {
      e.stopPropagation();
      $('importMenu').hidden = !$('importMenu').hidden;
    });
    document.addEventListener('click', () => { $('importMenu').hidden = true; });
    $('importFileBtn').addEventListener('click', () => rpc('importWallpaperFile').catch((e) => toast(e.message, 'err')));
    $('emptyImportBtn').addEventListener('click', () => rpc('importWallpaperFile').catch((e) => toast(e.message, 'err')));
    $('importWebBtn').addEventListener('click', () => {
      $('webUrlInput').value = '';
      $('webModal').hidden = false;
      setTimeout(() => $('webUrlInput').focus(), 20);
    });
    $('webUrlConfirmBtn').addEventListener('click', async () => {
      const url = $('webUrlInput').value.trim();
      if (!url) { toast('请输入 HTTPS 地址或本地 HTML 路径', 'err'); return; }
      try {
        const res = await rpc('importWallpaperWeb', { url });
        closeModal('webModal');
        toast(res.message || '已添加网页壁纸', 'ok');
        await loadBootstrap();
      } catch (err) {
        toast(err.message, 'err');
      }
    });

    $('createWallpaperAiBtn').addEventListener('click', () => rpc('openCreator', { domain: 'wallpaper' }).catch((e) => toast(e.message, 'err')));
    $('emptyAiBtn').addEventListener('click', () => rpc('openCreator', { domain: 'wallpaper' }).catch((e) => toast(e.message, 'err')));
    $('createWidgetAiBtn').addEventListener('click', () => rpc('openCreator', { domain: 'widget' }).catch((e) => toast(e.message, 'err')));
    $('emptyWidgetAiBtn').addEventListener('click', () => rpc('openCreator', { domain: 'widget' }).catch((e) => toast(e.message, 'err')));
    $('skillOpenCreatorBtn').addEventListener('click', () => rpc('openCreator', { domain: state.skillDomain }).catch((e) => toast(e.message, 'err')));

    // Inspector
    $('closeInspectorBtn').addEventListener('click', () => {
      state.inspectorOpen = false;
      renderInspector();
    });
    $('inspectorMonitor').addEventListener('change', (e) => { state.selectedMonitorId = e.target.value; });
    $('inspectorApplyBtn').addEventListener('click', () => { if (state.selectedWallpaperId) applyWallpaper(state.selectedWallpaperId); });
    $('inspectorFavBtn').addEventListener('click', () => { if (state.selectedWallpaperId) toggleFavorite(state.selectedWallpaperId); });
    $('inspectorParamsBtn').addEventListener('click', () => {
      if (state.selectedWallpaperId) rpc('configureWebWallpaper', { id: state.selectedWallpaperId }).catch((e) => toast(e.message, 'err'));
    });
    $('inspectorOpenFolderBtn').addEventListener('click', () => {
      if (state.selectedWallpaperId) rpc('openWallpaperFolder', { id: state.selectedWallpaperId }).catch((e) => toast(e.message, 'err'));
    });
    $('inspectorRemoveBtn').addEventListener('click', () => {
      const item = state.wallpapers.find((w) => w.id === state.selectedWallpaperId);
      if (!item) return;
      openConfirm('移出壁纸库', `确定将「${item.title}」从桌面库移出吗？`, () => removeWallpaper(item.id));
    });
    ['quickLayoutSelect', 'quickScaleSelect', 'quickFpsSelect'].forEach((id) => {
      $(id).addEventListener('change', () => {
        savePerformance({
          layout: $('quickLayoutSelect').value,
          scale: $('quickScaleSelect').value,
          fpsCap: Number($('quickFpsSelect').value) || 30,
        });
      });
    });

    // Widgets
    $('widgetSearch').addEventListener('input', (e) => { state.widgetQuery = e.target.value; renderWidgets(); });
    $('refreshWidgetsBtn').addEventListener('click', refreshWidgets);
    $('openWidgetCreateBtn').addEventListener('click', () => { $('widgetPresetModal').hidden = false; });
    $('emptyWidgetAddBtn').addEventListener('click', () => { $('widgetPresetModal').hidden = false; });

    // Performance
    $('savePerfBtn').addEventListener('click', () => savePerformance());
    $('perfVideoVolume').addEventListener('input', (e) => { $('perfVolumeText').textContent = `${e.target.value}%`; });
    document.querySelectorAll('#perfRatePills button').forEach((btn) => {
      btn.addEventListener('click', () => {
        document.querySelectorAll('#perfRatePills button').forEach((b) => b.classList.remove('active'));
        btn.classList.add('active');
      });
    });
    document.querySelectorAll('#focalGrid button').forEach((btn) => {
      btn.addEventListener('click', () => {
        document.querySelectorAll('#focalGrid button').forEach((b) => b.classList.remove('active'));
        btn.classList.add('active');
      });
    });
    document.querySelectorAll('[data-video-act]').forEach((btn) => {
      btn.addEventListener('click', () => {
        rpc('videoAction', { action: Number(btn.dataset.videoAct) }).catch((e) => toast(e.message, 'err'));
      });
    });

    // AI Profiles
    $('newAiProfileBtn').addEventListener('click', () => {
      const draft = {
        id: 'custom-' + Date.now(),
        name: '新 API 配置 ' + (state.aiProfiles.length + 1),
        serviceType: 'OpenAI Compatible',
        baseUrl: '',
        model: '',
        imageBaseUrl: '',
        imageModel: '',
        hasKey: false,
        hasImageKey: false,
        configured: false,
        lastOk: true,
        lastMessage: '填写 Base URL 与 API Key，再点击「探测模型」或手动输入。',
        isNew: true,
      };
      state.aiProfiles.push(draft);
      state.selectedAiId = draft.id;
      state.aiProbedModels = [];
      renderAiList();
      fillAiForm(draft);
      $('aiName').focus();
    });
    $('aiRevealKeyBtn').addEventListener('click', async () => {
      const input = $('aiApiKey');
      if (input.type === 'text') {
        input.type = 'password';
        $('aiRevealKeyBtn').textContent = '显示';
        return;
      }
      if (input.value === '************************' && state.selectedAiId) {
        try {
          const res = await rpc('getAiProfileKey', { id: state.selectedAiId });
          if (res.key) input.value = res.key;
        } catch (err) {
          toast(err.message, 'err');
        }
      }
      input.type = 'text';
      $('aiRevealKeyBtn').textContent = '隐藏';
    });
    $('aiCopyKeyBtn').addEventListener('click', async () => {
      let key = $('aiApiKey').value;
      if (key === '************************' && state.selectedAiId) {
        try {
          const res = await rpc('getAiProfileKey', { id: state.selectedAiId });
          key = res.key || '';
        } catch (err) {
          toast(err.message, 'err');
          return;
        }
      }
      if (!key) { toast('当前配置没有 API Key', 'err'); return; }
      copyText(key, 'API Key 已复制');
    });
    $('aiProbeModelsBtn').addEventListener('click', async () => {
      setAiStatus('正在探测可用模型…');
      $('aiProbeModelsBtn').disabled = true;
      try {
        const res = await rpc('probeAiModels', {
          id: state.selectedAiId,
          baseUrl: $('aiBaseUrl').value.trim(),
          apiKey: $('aiApiKey').value.trim(),
        });
        state.aiProbedModels = res.models || [];
        renderAiModelChips();
        if (!$('aiModel').value.trim() && res.recommendedModel) {
          $('aiModel').value = res.recommendedModel;
        }
        setAiStatus(res.message || `探测到 ${state.aiProbedModels.length} 个模型`, 'ok');
      } catch (err) {
        setAiStatus(err.message, 'err');
      } finally {
        $('aiProbeModelsBtn').disabled = false;
      }
    });
    $('aiTestBtn').addEventListener('click', async () => {
      setAiStatus('正在测试连接…');
      $('aiTestBtn').disabled = true;
      try {
        const res = await rpc('testAiConnection', {
          id: state.selectedAiId,
          name: $('aiName').value.trim(),
          baseUrl: $('aiBaseUrl').value.trim(),
          apiKey: $('aiApiKey').value.trim(),
          model: $('aiModel').value.trim(),
        });
        if (res.models && res.models.length) {
          state.aiProbedModels = res.models;
          renderAiModelChips();
        }
        setAiStatus(res.message || '连接正常', 'ok');
      } catch (err) {
        setAiStatus(err.message, 'err');
      } finally {
        $('aiTestBtn').disabled = false;
      }
    });
    $('aiSaveBtn').addEventListener('click', async () => {
      try {
        const res = await rpc('saveAiProfile', {
          id: state.selectedAiId,
          name: $('aiName').value.trim(),
          serviceType: $('aiServiceType').value,
          baseUrl: $('aiBaseUrl').value.trim(),
          apiKey: $('aiApiKey').value.trim(),
          model: $('aiModel').value.trim(),
          imageBaseUrl: $('aiImageBaseUrl').value.trim(),
          imageModel: $('aiImageModel').value.trim(),
          imageApiKey: $('aiImageApiKey').value.trim(),
        });
        setAiStatus(res.message || '配置已保存', 'ok');
        toast('AI 配置已保存', 'ok');
        await loadAiProfiles();
      } catch (err) {
        setAiStatus(err.message, 'err');
      }
    });
    $('aiDeleteBtn').addEventListener('click', () => {
      const p = state.aiProfiles.find((x) => x.id === state.selectedAiId);
      if (!p) return;
      openConfirm('删除 AI 配置', `确定删除配置「${p.name}」吗？`, async () => {
        try {
          if (!p.isNew) await rpc('deleteAiProfile', { id: p.id });
          state.aiProfiles = state.aiProfiles.filter((x) => x.id !== p.id);
          state.selectedAiId = state.aiProfiles[0]?.id || '';
          toast('已删除配置', 'ok');
          await loadAiProfiles();
        } catch (err) {
          toast(err.message, 'err');
        }
      });
    });

    // Skills
    document.querySelectorAll('#skillDomainToggle button').forEach((btn) => {
      btn.addEventListener('click', () => {
        document.querySelectorAll('#skillDomainToggle button').forEach((b) => b.classList.remove('active'));
        btn.classList.add('active');
        state.skillDomain = btn.dataset.domain;
        loadSkills();
      });
    });
    $('copyPromptBtn').addEventListener('click', () => copyText(state.skillData.prompt, '已复制外部 Agent 提示词'));
    $('copyInstallBtn').addEventListener('click', () => copyText(state.skillData.install, '已复制安装命令'));
    $('copySpecBtn').addEventListener('click', () => copyText(state.skillData.spec, '已复制完整 SKILL.md'));
    $('openSkillFolderBtn').addEventListener('click', () => rpc('openSkillFolder').catch((e) => toast(e.message, 'err')));

    // Logs
    document.querySelectorAll('#logLevelFilter button').forEach((btn) => {
      btn.addEventListener('click', () => {
        document.querySelectorAll('#logLevelFilter button').forEach((b) => b.classList.remove('active'));
        btn.classList.add('active');
        state.logLevel = btn.dataset.level;
        renderLogs();
      });
    });
    $('logSearchInput').addEventListener('input', (e) => { state.logQuery = e.target.value; renderLogs(); });
    $('refreshLogsBtn').addEventListener('click', loadLogs);
    $('openLogsFolderBtn').addEventListener('click', () => rpc('openLogsFolder').catch((e) => toast(e.message, 'err')));
    $('openLiveLogBtn').addEventListener('click', () => rpc('openLiveLogWindow').catch((e) => toast(e.message, 'err')));

    // Modals
    document.querySelectorAll('[data-close-modal]').forEach((btn) => {
      btn.addEventListener('click', () => closeModal(btn.dataset.closeModal));
    });
    document.querySelectorAll('.modal-backdrop').forEach((backdrop) => {
      backdrop.addEventListener('click', (e) => {
        if (e.target === backdrop) closeModal(backdrop.id);
      });
    });
    $('confirmOkBtn').addEventListener('click', async () => {
      const fn = state.confirmHandler;
      closeModal('confirmModal');
      if (fn) await fn();
    });

    // Drag & Drop via WebView2 AdditionalObjects (real native file paths)
    let dragDepth = 0;
    window.addEventListener('dragenter', (e) => {
      e.preventDefault();
      dragDepth++;
      $('dropOverlay').hidden = false;
    });
    window.addEventListener('dragover', (e) => { e.preventDefault(); });
    window.addEventListener('dragleave', (e) => {
      e.preventDefault();
      dragDepth = Math.max(0, dragDepth - 1);
      if (dragDepth === 0) $('dropOverlay').hidden = true;
    });
    window.addEventListener('drop', (e) => {
      e.preventDefault();
      dragDepth = 0;
      $('dropOverlay').hidden = true;
      const files = e.dataTransfer ? Array.from(e.dataTransfer.files || []) : [];
      if (files.length === 0) return;
      if (hasHost() && window.chrome.webview.postMessageWithAdditionalObjects) {
        window.chrome.webview.postMessageWithAdditionalObjects({ id: 0, action: 'importDroppedFiles' }, files);
        toast(`正在导入 ${files.length} 个文件…`);
      } else {
        toast('当前环境不支持拖入导入，请点击「导入」选择文件。', 'err');
      }
    });

    // Keyboard shortcuts
    window.addEventListener('keydown', (e) => {
      if (e.key === 'Escape') {
        for (const id of ['confirmModal', 'widgetPresetModal', 'webModal']) {
          if (!$(id).hidden) { closeModal(id); return; }
        }
        if (state.inspectorOpen) {
          state.inspectorOpen = false;
          renderInspector();
        }
        return;
      }
      const tag = (e.target && e.target.tagName) || '';
      if (e.key === '/' && tag !== 'INPUT' && tag !== 'TEXTAREA' && tag !== 'SELECT') {
        e.preventDefault();
        if (state.tab === 'wallpapers') $('wallpaperSearch').focus();
        else if (state.tab === 'widgets') $('widgetSearch').focus();
        else if (state.tab === 'logs') $('logSearchInput').focus();
      }
    });
  }

  initPresets();
  wireEvents();
  if (hasHost()) {
    loadBootstrap();
  } else {
    renderWallpaperChips();
    renderWidgetChips();
  }
})();
