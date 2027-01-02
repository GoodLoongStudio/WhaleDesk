(() => {
  'use strict';

  const WALLPAPER_FILTERS = ['全部', '动态', '静态', '猫咪', '风景', '科幻', '治愈', '简约', '收藏', '最近使用'];
  const WIDGET_FILTERS = ['全部', '时钟', '天气', '效率', '信息', '系统', '娱乐'];
  const WIDGET_PRESETS = [
    { id: 'glass-clock', title: '磨砂玻璃时钟', desc: '简洁现代时间与日期卡片' },
    { id: 'today-tasks', title: '今日待办', desc: '实时读取本地待办任务列表' },
    { id: 'weather-glass', title: '磨砂玻璃天气', desc: '当前温度与天气状态卡片' },
    { id: 'calendar', title: '月历视图', desc: '清爽高亮今日日期的月历' },
    { id: 'system', title: '系统监控', desc: 'CPU / 内存占用实时仪表' },
    { id: 'music', title: '正在播放', desc: '媒体播放信息与进度卡片' },
    { id: 'auto', title: '自动轮换下一个', desc: '快速添加下一个可用预设' },
  ];

  const VALID_TABS = new Set(['wallpapers', 'widgets', 'performance', 'ai', 'skills', 'logs', 'about']);

  const I18N = {
    'zh-CN': {
      'nav.group.content': '内容管理',
      'nav.group.settings': '设置中心',
      'nav.group.system': '诊断与帮助',
      'nav.wallpapers': '壁纸库',
      'nav.widgets': '桌面小组件',
      'nav.performance': '常规与性能',
      'nav.ai': 'AI 模型与接口',
      'nav.skills': 'AI 创作扩展',
      'nav.logs': '运行日志',
      'nav.about': '关于与诊断',
      'sidebar.automation': '自动化与播放列表',
      'theme.dark': '暗',
      'theme.light': '亮',
      'theme.system': '自动',
      'wp.title': '壁纸库',
      'wg.title': '桌面小组件',
      'perf.title': '常规与性能',
      'perf.generalTitle': '系统与启动',
      'perf.autoStart': '开机自动启动',
      'perf.autoStartDesc': '登录 Windows 后静默恢复动态壁纸与桌面搜索',
      'perf.winStartupBtn': 'Windows 启动项设置',
      'perf.onboardingBtn': '重新打开新手引导',
      'ai.title': 'AI 模型与接口',
      'skills.title': 'AI 创作扩展',
      'logs.title': '运行日志',
      'about.title': '关于与诊断',
      'about.subtitle': '版本信息、隐私声明、外部内容挂载状态与一键脱敏诊断导出',
      'about.exportBtn': '导出脱敏诊断包 (.zip)',
      'about.diagTitle': '诊断与日志导出',
      'about.diagDesc': '导出前会自动脱敏 API Key / Bearer Token 等敏感字段，不包含原始崩溃转储二进制。',
      'about.logsDirLabel': '日志目录',
      'about.crashesDirLabel': '崩溃目录',
      'about.revealBtn': '定位文件',
      'about.openLogs': '打开日志目录',
      'about.exportShort': '导出诊断包',
      'about.linksTitle': '隐私、许可与反馈',
      'about.linksDesc': 'WhaleDesK 默认本地运行、零额外云端遥测，仅在你主动配置 AI 接口时发起请求。',
      'about.privacyBtn': '隐私政策',
      'about.noticesBtn': '第三方开源许可',
      'about.onboardingBtn': '重新打开新手引导',
      'about.issuesBtn': '问题反馈 (GitHub Issues)',
      'about.repoBtn': '项目仓库',
      'compat.openSettings': '前往 Windows 背景设置',
      'compat.dontRemind': '不再提醒',
      'compat.close': '关闭',
      'monitor.selectTitle': '显示器选择',
      'monitor.topoTitle': '多显示器拓扑与布局',
      'monitor.allBtn': '全局',
      'monitor.identifyBtn': '标识屏幕',
      'monitor.layoutLabel': '多屏布局',
      'monitor.cancelBtn': '取消',
      'monitor.confirmBtn': '确认',
      'safemode.restore': '恢复上次壁纸',
      'safemode.dismiss': '保持停止并重选壁纸',
      'perf.syncWallpaper': '同步壁纸封面为 Windows 静态底图',
      'perf.syncWallpaperDesc': '开机秒出图不黑屏，同时自动替换 Windows 聚焦 / 幻灯片',
      'about.openBackups': '打开配置备份',
    },
    'en-US': {
      'nav.group.content': 'Content',
      'nav.group.settings': 'Settings',
      'nav.group.system': 'Help & Diag',
      'nav.wallpapers': 'Wallpapers',
      'nav.widgets': 'Widgets',
      'nav.performance': 'General & Perf',
      'nav.ai': 'AI Models',
      'nav.skills': 'Creator Skill',
      'nav.logs': 'Logs',
      'nav.about': 'About & Diag',
      'sidebar.automation': 'Automation & Playlists',
      'theme.dark': 'Dark',
      'theme.light': 'Light',
      'theme.system': 'Auto',
      'wp.title': 'Wallpaper Library',
      'wg.title': 'Desktop Widgets',
      'perf.title': 'General & Performance',
      'perf.generalTitle': 'System & Startup',
      'perf.autoStart': 'Launch at Windows startup',
      'perf.autoStartDesc': 'Quietly restore dynamic wallpapers and desktop search after sign-in',
      'perf.winStartupBtn': 'Windows Startup Settings',
      'perf.onboardingBtn': 'Re-run Setup Wizard',
      'ai.title': 'AI Model Profiles',
      'skills.title': 'AI Creator Skill',
      'logs.title': 'Runtime Logs',
      'about.title': 'About & Diagnostics',
      'about.subtitle': 'Version info, privacy policy, external mounts, and one-click redacted diagnostic export',
      'about.exportBtn': 'Export Redacted Diagnostics (.zip)',
      'about.diagTitle': 'Diagnostics Export',
      'about.diagDesc': 'Secrets such as API keys and Bearer tokens are redacted automatically; raw crash dump binaries are excluded.',
      'about.logsDirLabel': 'Logs Folder',
      'about.crashesDirLabel': 'Crashes Folder',
      'about.revealBtn': 'Show in Folder',
      'about.openLogs': 'Open Logs Folder',
      'about.exportShort': 'Export Bundle',
      'about.linksTitle': 'Privacy, Licenses & Feedback',
      'about.linksDesc': 'WhaleDesK runs locally with zero telemetry. Network calls occur only when you configure an AI provider.',
      'about.privacyBtn': 'Privacy Policy',
      'about.noticesBtn': 'Third-Party Notices',
      'about.onboardingBtn': 'Re-run Setup Wizard',
      'about.issuesBtn': 'Report Issue (GitHub)',
      'about.repoBtn': 'Repository',
      'compat.openSettings': 'Windows Background Settings',
      'compat.dontRemind': "Don't warn again",
      'compat.close': 'Close',
      'monitor.selectTitle': 'Display Target',
      'monitor.topoTitle': 'Multi-Monitor Topology & Layout',
      'monitor.allBtn': 'All Displays',
      'monitor.identifyBtn': 'Identify',
      'monitor.layoutLabel': 'Multi-Monitor Layout',
      'monitor.cancelBtn': 'Cancel',
      'monitor.confirmBtn': 'Confirm',
      'safemode.restore': 'Restore Previous Wallpaper',
      'safemode.dismiss': 'Keep Stopped & Choose Another',
      'perf.syncWallpaper': 'Sync cover as Windows static wallpaper',
      'perf.syncWallpaperDesc': 'Prevents black flash on boot and replaces Spotlight / Slideshow',
      'about.openBackups': 'Open Config Backups',
    },
  };

  function readInitParams() {
    try {
      return new URLSearchParams(window.location.search);
    } catch { return new URLSearchParams(); }
  }

  const initParams = readInitParams();

  function readSavedLang() {
    try {
      const qLang = initParams.get('lang');
      if (qLang === 'en-US' || qLang === 'zh-CN') return qLang;
      const saved = window.localStorage && window.localStorage.getItem('whaledesk.lang');
      return saved === 'en-US' ? 'en-US' : 'zh-CN';
    } catch { return 'zh-CN'; }
  }

  const initTheme = initParams.get('theme');
  const initThemeMode = initParams.get('themeMode');

  const state = {
    tab: 'wallpapers',
    lang: readSavedLang(),
    themeMode: (initThemeMode === 'light' || initThemeMode === 'dark' || initThemeMode === 'system')
      ? initThemeMode
      : (initTheme === 'light' ? 'light' : 'dark'),
    resolvedDark: initTheme !== 'light',
    about: null,
    safeMode: null,
    bgCompat: null,
    bgCompatSessionClosed: false,
    lastDiagZip: '',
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
    pendingMonitorId: null,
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
  let uiReadySent = false;
  let tabsPrewarmed = false;
  const renderKeys = {
    wpChips: '',
    wpGrid: '',
    wgChips: '',
    wgGrid: '',
    aiList: '',
    logs: '',
  };

  function notifyUiReadyOnce() {
    if (uiReadySent) return;
    uiReadySent = true;
    if (!hasHost()) return;
    requestAnimationFrame(() => requestAnimationFrame(() => {
      try { window.chrome.webview.postMessage({ id: 0, action: 'uiReady' }); } catch {}
    }));
  }

  function prewarmSecondaryTabsOnce() {
    if (tabsPrewarmed || !hasHost()) return;
    tabsPrewarmed = true;
    setTimeout(() => {
      loadAbout(true);
      loadAiProfiles(true);
      loadSkills(true);
      loadLogs(true);
    }, 80);
  }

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
    if (name === 'selectTab' && data && typeof data.tab === 'string' && VALID_TABS.has(data.tab)) {
      switchTab(data.tab);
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
    if (id === 'monitorModal') state.pendingMonitorId = null;
  }

  function openMonitorModal() {
    const modal = $('monitorModal');
    if (!modal) return;
    state.pendingMonitorId = state.selectedMonitorId;
    modal.hidden = false;
    const canvas = $('wallpaperTopologyCanvas');
    if (canvas) canvas.dataset.topoKey = '';
    requestAnimationFrame(() => renderMonitorSelects());
  }

  function applyTheme(mode, resolvedDark) {
    state.themeMode = mode || 'dark';
    state.resolvedDark = !!resolvedDark;
    document.documentElement.setAttribute('data-theme', state.resolvedDark ? 'dark' : 'light');
    document.querySelectorAll('.theme-btn').forEach((btn) => {
      btn.classList.toggle('active', btn.dataset.themeChoice === state.themeMode);
    });
  }

  function applyLanguage(lang) {
    const target = lang === 'en-US' ? 'en-US' : 'zh-CN';
    state.lang = target;
    document.documentElement.lang = target;
    try { window.localStorage && window.localStorage.setItem('whaledesk.lang', target); } catch {}
    const dict = I18N[target] || I18N['zh-CN'];
    document.querySelectorAll('[data-i18n]').forEach((el) => {
      const key = el.getAttribute('data-i18n');
      if (key && dict[key]) el.textContent = dict[key];
    });
    document.querySelectorAll('.lang-btn').forEach((btn) => {
      btn.classList.toggle('active', btn.dataset.langChoice === target);
    });
    const placeholders = target === 'en-US'
      ? { wallpaperSearch: 'Search wallpapers… (Press /)', widgetSearch: 'Search widgets…', logSearchInput: 'Filter logs by module or keyword…' }
      : { wallpaperSearch: '搜索壁纸… (按 / 聚焦)', widgetSearch: '搜索小组件…', logSearchInput: '按模块或关键字过滤日志…' };
    Object.entries(placeholders).forEach(([id, text]) => {
      const el = $(id);
      if (el) el.placeholder = text;
    });
    renderSafeModeBanner();
    renderBgCompatBanner();
    renderMonitorSelects();
  }

  function switchTab(tab) {
    state.tab = tab;
    document.querySelectorAll('.nav-item').forEach((btn) => {
      const active = btn.dataset.tab === tab;
      btn.classList.toggle('active', active);
      btn.setAttribute('aria-selected', active ? 'true' : 'false');
    });
    document.querySelectorAll('.view').forEach((view) => {
      view.classList.toggle('active', view.id === 'view-' + tab);
    });
    $('importMenu').hidden = true;
    if (tab === 'widgets') refreshWidgets();
    else if (tab === 'performance') {
      renderPerformance();
      requestAnimationFrame(() => renderMonitorSelects());
    }
    else if (tab === 'ai') loadAiProfiles();
    else if (tab === 'skills') loadSkills();
    else if (tab === 'logs') loadLogs();
    else if (tab === 'about') loadAbout();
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

  function renderSafeModeBanner() {
    const banner = $('safeModeBanner');
    if (!banner) return;
    const sm = state.safeMode;
    const show = !!(sm && sm.active);
    banner.hidden = !show;
    if (!show) return;
    const isEn = state.lang === 'en-US';
    const crashes = Number(sm.consecutiveCrashes) || 0;
    $('safeModeTitle').textContent = isEn
      ? `Safe Mode Active${crashes > 0 ? ` (${crashes} interrupted boot${crashes > 1 ? 's' : ''})` : ''}`
      : `安全模式已启用${crashes > 0 ? `（检测到 ${crashes} 次启动异常中断）` : ''}`;
    $('safeModeDesc').textContent = isEn
      ? 'Automatic wallpaper loading was paused to prevent a crash loop. Restore your previous wallpaper or pick a different one.'
      : (sm.reason || '检测到上次动态壁纸启动异常中断，已暂停自动加载以防死循环。你可以恢复上次壁纸，或保持停止后重新选择。');
  }

  function renderBgCompatBanner() {
    const banner = $('bgCompatBanner');
    if (!banner) return;
    const c = state.bgCompat;
    const show = !!(c && c.conflicting && !c.dismissed && !state.bgCompatSessionClosed);
    banner.hidden = !show;
    if (!show) return;
    const isEn = state.lang === 'en-US';
    const isSpotlight = c.type === 'spotlight';
    $('bgCompatTitle').textContent = isEn
      ? (isSpotlight ? 'Windows Spotlight is currently enabled' : 'Windows Slideshow is currently enabled')
      : (isSpotlight ? '检测到当前正在使用「Windows 聚焦」' : '检测到当前正在使用「幻灯片放映」');
    $('bgCompatDesc').textContent = isEn
      ? 'Windows periodically swaps desktop layers during background transitions, which can briefly cover live wallpapers. Switch to Picture or Solid Color for best stability.'
      : '系统定期换图时可能短暂盖住动态壁纸并造成层级抖动。建议在 Windows 背景设置中改为静态「图片」或「纯色」。';
  }

  function renderMonitorTopology(container, options = {}) {
    if (!container) return;
    const boxW = container.clientWidth;
    const boxH = container.clientHeight;
    if (boxW <= 0 || boxH <= 0) {
      container.dataset.topoKey = '';
      return;
    }
    const monitors = state.monitors || [];
    const selectedId = options.selectedId !== undefined ? options.selectedId : state.selectedMonitorId;
    const topoKey = JSON.stringify(monitors.map((m, idx) => [
      m.id, m.index || idx + 1, m.name, m.primary ? 1 : 0, m.left, m.top, m.width, m.height,
    ])) + '|' + selectedId + '|' + state.lang + '|' + boxW + 'x' + boxH;
    if (container.dataset.topoKey === topoKey) return;
    container.dataset.topoKey = topoKey;
    container.innerHTML = '';
    if (monitors.length === 0) {
      const empty = document.createElement('div');
      empty.className = 'topo-empty';
      empty.textContent = state.lang === 'en-US' ? 'No displays detected' : '未检测到显示器';
      container.appendChild(empty);
      return;
    }

    const normalized = monitors.map((m, idx) => {
      const width = Number(m.width) > 0 ? Number(m.width) : 1920;
      const height = Number(m.height) > 0 ? Number(m.height) : 1080;
      const left = Number.isFinite(Number(m.left)) ? Number(m.left) : idx * width;
      const top = Number.isFinite(Number(m.top)) ? Number(m.top) : 0;
      return {
        raw: m,
        index: Number(m.index) > 0 ? Number(m.index) : idx + 1,
        left,
        top,
        width,
        height,
        right: left + width,
        bottom: top + height,
      };
    });

    const minL = Math.min(...normalized.map((n) => n.left));
    const minT = Math.min(...normalized.map((n) => n.top));
    const maxR = Math.max(...normalized.map((n) => n.right));
    const maxB = Math.max(...normalized.map((n) => n.bottom));
    const spanW = Math.max(1, maxR - minL);
    const spanH = Math.max(1, maxB - minT);

    const padX = 24;
    const padY = 20;
    const availW = Math.max(40, boxW - padX * 2);
    const availH = Math.max(30, boxH - padY * 2);
    const scale = Math.min(availW / spanW, availH / spanH);
    const drawW = spanW * scale;
    const drawH = spanH * scale;
    const offX = (boxW - drawW) * 0.5;
    const offY = (boxH - drawH) * 0.5;

    for (const n of normalized) {
      const m = n.raw;
      const rawX = offX + (n.left - minL) * scale;
      const rawY = offY + (n.top - minT) * scale;
      const rawW = n.width * scale;
      const rawH = n.height * scale;
      const inset = Math.min(2, rawW * 0.06, rawH * 0.06);
      const x = rawX + inset;
      const y = rawY + inset;
      const w = Math.max(12, rawW - inset * 2);
      const h = Math.max(12, rawH - inset * 2);

      const btn = document.createElement('button');
      btn.type = 'button';
      const isSelected = !!(selectedId && selectedId === m.id);
      const isGlobalAll = !selectedId;
      const tight = w < 74 || h < 54;
      btn.className = 'topo-screen'
        + (isSelected ? ' active' : '')
        + (isGlobalAll ? ' global-all' : '')
        + (tight ? ' topo-tight' : '');
      btn.style.left = `${x.toFixed(1)}px`;
      btn.style.top = `${y.toFixed(1)}px`;
      btn.style.width = `${w.toFixed(1)}px`;
      btn.style.height = `${h.toFixed(1)}px`;
      btn.title = `${m.primary ? '[主屏] ' : ''}${m.name || ''} · ${n.width}×${n.height} @ (${n.left},${n.top})`;

      const star = m.primary ? '<span class="topo-primary-star">★</span>' : '';
      const resText = `${n.width}×${n.height}`;
      const displayName = m.name || (m.primary ? '主显示器' : '显示器');
      let inner = `<span class="topo-index">#${n.index}${star}</span>`;
      if (w >= 62 && h >= 44) {
        inner += `<span class="topo-meta">${esc(resText)}</span>`;
      }
      if (w >= 76 && h >= 64) {
        inner += `<span class="topo-meta topo-name">${esc(displayName)}</span>`;
      }
      btn.innerHTML = inner;

      btn.addEventListener('click', () => {
        if (options.onSelect) {
          options.onSelect(m.id);
        } else {
          state.selectedMonitorId = state.selectedMonitorId === m.id ? '' : m.id;
          renderMonitorSelects();
        }
      });
      if (options.onConfirm) {
        btn.addEventListener('dblclick', () => options.onConfirm(m.id));
      }
      container.appendChild(btn);
    }
  }

  function renderMonitorSelects() {
    const sel = $('inspectorMonitor');
    const prev = state.selectedMonitorId;
    if (sel) {
      sel.innerHTML = '';
      const globalOpt = document.createElement('option');
      globalOpt.value = '';
      globalOpt.textContent = state.lang === 'en-US' ? 'All / Current Layout' : '全局 / 当前布局';
      sel.appendChild(globalOpt);
      for (const m of state.monitors) {
        const opt = document.createElement('option');
        opt.value = m.id;
        opt.textContent = (m.primary ? (state.lang === 'en-US' ? 'Primary · ' : '主屏 · ') : (state.lang === 'en-US' ? 'Display · ' : '显示器 · '))
          + (m.name || '未命名显示器');
        sel.appendChild(opt);
      }
      sel.value = prev;
      if (sel.value !== prev) {
        state.selectedMonitorId = '';
        sel.value = '';
      }
    }

    const modal = $('monitorModal');
    const modalOpen = !!(modal && !modal.hidden);
    const activeId = modalOpen && state.pendingMonitorId !== null
      ? state.pendingMonitorId
      : state.selectedMonitorId;

    const globalBtn = $('monitorGlobalBtn');
    if (globalBtn) globalBtn.classList.toggle('active', !activeId);

    const count = (state.monitors || []).length;
    const isEn = state.lang === 'en-US';
    const committedMon = state.monitors.find((m) => m.id === state.selectedMonitorId);
    const triggerBtn = $('openMonitorModalBtn');
    const triggerLabel = $('monitorTriggerLabel');
    if (triggerBtn) triggerBtn.classList.toggle('has-selection', !!committedMon);
    if (triggerLabel) {
      if (committedMon) {
        triggerLabel.textContent = `${isEn ? 'Display' : '显示器'}: #${committedMon.index || 1}${committedMon.primary ? ' ★' : ''}`;
      } else {
        triggerLabel.textContent = `${isEn ? 'Displays: All' : '显示器: 全局'}${count > 1 ? ` (${count})` : ''}`;
      }
    }

    const stripHint = $('monitorStripSummary');
    if (stripHint) {
      const targetMon = state.monitors.find((m) => m.id === activeId);
      stripHint.textContent = targetMon
        ? (isEn ? `Selected: #${targetMon.index || 1} ${targetMon.name || ''} · Click Confirm to apply` : `已选目标：#${targetMon.index || 1} ${targetMon.name || ''} · 点击确认生效`)
        : (isEn ? `${count} display(s) · Click a screen to target, double-click to confirm` : `共 ${count} 块屏幕 · 点击图块选择目标，双击可直接确认`);
    }
    const perfHint = $('perfTopologySummary');
    if (perfHint) {
      perfHint.textContent = isEn
        ? `${count} display(s) · Scaled from true virtual desktop coordinates`
        : `已连接 ${count} 块显示器 · 按真实虚拟桌面坐标与长宽比绘制`;
    }

    if (modalOpen) {
      renderMonitorTopology($('wallpaperTopologyCanvas'), {
        selectedId: activeId,
        onSelect: (id) => {
          state.pendingMonitorId = state.pendingMonitorId === id ? '' : id;
          renderMonitorSelects();
        },
        onConfirm: (id) => {
          state.selectedMonitorId = id;
          state.pendingMonitorId = null;
          closeModal('monitorModal');
          renderMonitorSelects();
        },
      });
    }
    if (state.tab === 'performance') {
      renderMonitorTopology($('perfTopologyCanvas'), { selectedId: state.selectedMonitorId });
    }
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
    const counts = WALLPAPER_FILTERS.map((_, idx) => state.wallpapers.filter((w) => matchesWallpaperFilter(w, idx)).length);
    const key = counts.join(',') + '|' + state.wallpaperFilter;
    if (key === renderKeys.wpChips && bar.childElementCount === WALLPAPER_FILTERS.length) return;
    renderKeys.wpChips = key;
    bar.innerHTML = '';
    WALLPAPER_FILTERS.forEach((label, idx) => {
      const count = counts[idx];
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

  function syncWallpaperSelection() {
    const grid = $('wallpaperGrid');
    if (!grid) return;
    grid.querySelectorAll('.wp-card').forEach((card) => {
      card.classList.toggle('selected', card.dataset.wpId === state.selectedWallpaperId);
    });
  }

  function renderWallpapers() {
    $('navWallpaperCount').textContent = String(state.wallpapers.length);
    $('wallpaperSubtitle').textContent = `共 ${state.wallpapers.length} 项 · 支持直接拖入图片、视频或 .wdwall 包`;

    const list = filteredWallpapers();
    const grid = $('wallpaperGrid');
    const empty = $('wallpaperEmpty');
    const wpKey = JSON.stringify(list.map((w) => [
      w.id, w.title, w.description, w.kind, w.thumbUrl,
      !!w.active, !!w.favorite, !!w.missing, !!w.externalMount,
    ])) + '|' + state.wallpapers.length + '|' + state.wallpaperQuery.trim();
    if (wpKey === renderKeys.wpGrid && grid.childElementCount === list.length) {
      syncWallpaperSelection();
      renderInspector();
      return;
    }
    renderKeys.wpGrid = wpKey;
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
      card.dataset.wpId = item.id;
      const thumbHtml = item.thumbUrl
        ? `<img src="${esc(item.thumbUrl)}" alt="${esc(item.title)}" loading="lazy" decoding="async" />`
        : `<div class="wp-thumb-fallback kind-${esc(item.kind)}"><span>${esc(kindBadgeLabel(item.kind))}</span></div>`;
      card.innerHTML = `
        <div class="wp-thumb">
          ${thumbHtml}
          <div class="wp-badges">
            <span class="badge">${esc(kindBadgeLabel(item.kind))}</span>
            <span>
              ${item.active ? '<span class="badge badge-active">使用中</span> ' : ''}
              ${item.externalMount ? '<span class="badge badge-workshop">Workshop</span> ' : ''}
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
        syncWallpaperSelection();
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
    if (item.externalMount) badges.innerHTML += `<span class="badge badge-workshop">${item.workshopId ? 'Workshop #' + esc(item.workshopId) : '外部挂载'}</span>`;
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
    $('inspectorRemoveBtn').disabled = !!item.externalMount;
    $('inspectorRemoveBtn').title = item.externalMount ? '外部挂载或创意工坊内容为只读，请在对应平台管理' : '';

    if (state.perf) {
      $('quickLayoutSelect').value = state.perf.layout || 'span';
      $('quickScaleSelect').value = state.perf.scale || 'cover';
      $('quickFpsSelect').value = String(state.perf.fpsCap || 30);
    }
  }

  function renderWidgetChips() {
    const bar = $('widgetChips');
    const counts = WIDGET_FILTERS.map((_, idx) => state.widgets.filter((w) => matchesWidgetFilter(w, idx)).length);
    const key = counts.join(',') + '|' + state.widgetFilter;
    if (key === renderKeys.wgChips && bar.childElementCount === WIDGET_FILTERS.length) return;
    renderKeys.wgChips = key;
    bar.innerHTML = '';
    WIDGET_FILTERS.forEach((label, idx) => {
      const count = counts[idx];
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
    const wgKey = JSON.stringify(list.map((w) => [
      w.id, w.title, w.kind, w.thumbUrl, !!w.enabled, !!w.healthy, w.statusText, w.monitor, !!w.hasSettings,
    ])) + '|' + state.widgetFilter + '|' + q;
    if (wgKey === renderKeys.wgGrid && grid.childElementCount === list.length) return;
    renderKeys.wgGrid = wgKey;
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
        ? `<img src="${esc(w.thumbUrl)}" alt="${esc(w.title)}" loading="lazy" decoding="async" />`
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
    document.querySelectorAll('#perfLayoutPills button, #modalLayoutPills button').forEach((btn) => {
      btn.classList.toggle('active', btn.dataset.layout === (p.layout || 'span'));
    });
    $('perfScale').value = p.scale || 'cover';
    $('perfOtherAudio').value = p.otherAppAudioAction || 'mute';
    $('perfVideoLoop').checked = !!p.videoLoop;
    $('perfVideoMute').checked = !!p.videoMuted;
    const volPct = Math.round((Number(p.videoVolume) || 0) * 100);
    $('perfVideoVolume').value = String(volPct);
    $('perfVolumeText').textContent = `${volPct}%`;
    $('perfSyncAccent').checked = !!p.syncWindowsAccent;
    if ($('perfSyncWallpaper')) $('perfSyncWallpaper').checked = !!p.syncWindowsWallpaper;
    if ($('perfAutoStart')) {
      $('perfAutoStart').checked = !!p.autoStart;
      $('perfAutoStart').disabled = !!p.packagedStartup;
    }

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
      syncWindowsWallpaper: $('perfSyncWallpaper') ? $('perfSyncWallpaper').checked : false,
    };
  }

  const AI_PROVIDER_PRESETS = {
    deepseek: { name: 'DeepSeek 官方', serviceType: 'OpenAI Compatible', baseUrl: 'https://api.deepseek.com/v1', model: 'deepseek-chat' },
    openai: { name: 'OpenAI', serviceType: 'OpenAI Compatible', baseUrl: 'https://api.openai.com/v1', model: 'gpt-4.1-mini' },
    anthropic: { name: 'Anthropic Claude', serviceType: 'Anthropic Messages', baseUrl: 'https://api.anthropic.com/v1', model: 'claude-sonnet-4-20250514' },
    siliconflow: { name: '硅基流动', serviceType: 'OpenAI Compatible', baseUrl: 'https://api.siliconflow.cn/v1', model: 'deepseek-ai/DeepSeek-V3' },
    openrouter: { name: 'OpenRouter', serviceType: 'OpenAI Compatible', baseUrl: 'https://openrouter.ai/api/v1', model: 'openai/gpt-4.1-mini' },
    ollama: { name: 'Ollama 本地', serviceType: 'Ollama Local', baseUrl: 'http://127.0.0.1:11434/v1', model: 'qwen2.5:7b' },
    custom: { name: '自定义 API', serviceType: 'OpenAI Compatible', baseUrl: '', model: '' },
  };

  function isLocalAiEndpoint(baseUrl, serviceType) {
    const u = String(baseUrl || '').toLowerCase();
    const t = String(serviceType || '').toLowerCase();
    return t.includes('ollama') || u.includes('127.0.0.1') || u.includes('localhost') || u.includes('[::1]') || u.includes('0.0.0.0');
  }

  function makeUniqueAiName(baseName) {
    const base = String(baseName || '新 API 配置').trim() || '新 API 配置';
    const exists = (name) => state.aiProfiles.some((p) => String(p.name || '').trim().toLowerCase() === name.toLowerCase());
    if (!exists(base)) return base;
    for (let i = 2; i < 200; i++) {
      const candidate = `${base} ${i}`;
      if (!exists(candidate)) return candidate;
    }
    return `${base} ${Date.now() % 10000}`;
  }

  function clearAiInvalidMarks() {
    ['aiName', 'aiBaseUrl', 'aiApiKey', 'aiModel'].forEach((id) => {
      const el = $(id);
      if (el) el.classList.remove('input-invalid');
    });
  }

  function sanitizeApiKeyInput(val) {
    return String(val || '').replace(/[\r\n]+/g, '').trim().replace(/^bearer\s+/i, '').trim();
  }

  function updateAiKeyPlaceholder() {
    const keyEl = $('aiApiKey');
    if (!keyEl) return;
    keyEl.placeholder = isLocalAiEndpoint($('aiBaseUrl').value, $('aiServiceType').value)
      ? '本地服务无需 Key（可留空）'
      : 'sk-...';
  }

  function startNewAiDraft(presetKey = '') {
    const preset = AI_PROVIDER_PRESETS[presetKey] || null;
    let draft = state.aiProfiles.find((p) => p.isNew && !p.baseUrl && !p.model);
    if (!draft) {
      draft = {
        id: 'custom-' + Date.now() + '-' + Math.floor(Math.random() * 1000),
        name: makeUniqueAiName(preset ? preset.name : '新 API 配置'),
        serviceType: preset ? preset.serviceType : 'OpenAI Compatible',
        baseUrl: preset ? preset.baseUrl : '',
        model: preset ? preset.model : '',
        imageBaseUrl: '',
        imageModel: '',
        hasKey: false,
        hasImageKey: false,
        configured: false,
        lastOk: true,
        lastMessage: preset
          ? (presetKey === 'ollama'
            ? '已套用 Ollama 本地预设：无需 Key，点击「探测模型」或直接保存。'
            : `已套用「${preset.name}」预设，请填入 API Key 后点击「保存配置」。`)
          : '选择上方快捷预设，或手动填写 Base URL / API Key / Model 后点击「保存配置」。',
        isNew: true,
      };
      state.aiProfiles.push(draft);
    } else if (preset) {
      draft.name = makeUniqueAiName(preset.name);
      draft.serviceType = preset.serviceType;
      draft.baseUrl = preset.baseUrl;
      draft.model = preset.model;
      draft.lastOk = true;
      draft.lastMessage = presetKey === 'ollama'
        ? '已套用 Ollama 本地预设：无需 Key，点击「探测模型」或直接保存。'
        : `已套用「${preset.name}」预设，请填入 API Key 后点击「保存配置」。`;
    }
    state.selectedAiId = draft.id;
    state.aiProbedModels = [];
    renderKeys.aiList = '';
    renderAiList();
    fillAiForm(draft);
    const card = $('aiFormCard');
    if (card && card.scrollIntoView) card.scrollIntoView({ behavior: 'smooth', block: 'start' });
    if (preset && preset.baseUrl && presetKey !== 'ollama') $('aiApiKey').focus();
    else if (presetKey === 'custom') $('aiBaseUrl').focus();
    else $('aiName').focus();
  }

  function applyAiPreset(presetKey) {
    const preset = AI_PROVIDER_PRESETS[presetKey];
    if (!preset) return;
    const current = state.aiProfiles.find((p) => p.id === state.selectedAiId);
    if (!current || !current.isNew) {
      startNewAiDraft(presetKey);
      return;
    }
    current.serviceType = preset.serviceType;
    current.baseUrl = preset.baseUrl;
    current.model = preset.model;
    if (/^(新 API 配置|自定义 API|未命名配置)/.test(String(current.name || ''))) {
      current.name = makeUniqueAiName(preset.name);
    }
    current.lastOk = true;
    current.lastMessage = presetKey === 'ollama'
      ? '已套用 Ollama 本地预设：无需 Key，点击「探测模型」或直接保存。'
      : (presetKey === 'custom'
        ? '请填写 Base URL、API Key 与 Model 后点击「保存配置」。'
        : `已套用「${preset.name}」预设，请填入 API Key 后点击「保存配置」。`);
    renderKeys.aiList = '';
    renderAiList();
    fillAiForm(current);
    if (presetKey === 'custom') $('aiBaseUrl').focus();
    else if (presetKey === 'ollama') $('aiModel').focus();
    else $('aiApiKey').focus();
  }

  function renderAiList() {
    const pane = $('aiProfileList');
    const aiKey = JSON.stringify(state.aiProfiles.map((p) => [p.id, p.name, p.model, !!p.configured, !!p.isNew]));
    if (aiKey === renderKeys.aiList && pane.childElementCount === state.aiProfiles.length && state.aiProfiles.length > 0) {
      pane.querySelectorAll('.ai-profile-item').forEach((el) => {
        el.classList.toggle('active', el.dataset.aiId === state.selectedAiId);
      });
      return;
    }
    renderKeys.aiList = aiKey;
    pane.innerHTML = '';
    if (state.aiProfiles.length === 0) {
      pane.innerHTML = '<div style="padding:18px 8px;color:var(--text-muted);text-align:center;font-size:12px">还没有配置<br/>点上方「＋ 新增配置」</div>';
      return;
    }
    const firstConfigured = state.aiProfiles.find((p) => p.configured && !p.isNew);
    for (const p of state.aiProfiles) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'ai-profile-item' + (p.id === state.selectedAiId ? ' active' : '');
      btn.dataset.aiId = p.id;
      const isDefault = firstConfigured && firstConfigured.id === p.id;
      const tagHtml = p.isNew
        ? '<span class="ai-draft-tag">未保存</span>'
        : (isDefault ? '<span class="ai-default-tag">默认</span>' : '');
      btn.innerHTML = `
        <div class="ai-item-top">
          <span class="ai-item-name">${esc(p.name || '未命名配置')}</span>
          ${tagHtml}
        </div>
        <div class="ai-item-model">${esc(p.model || (p.isNew ? '点击右侧填写或选择预设' : '未填写模型'))}</div>
      `;
      btn.addEventListener('click', () => {
        state.selectedAiId = p.id;
        state.aiProbedModels = [];
        state.aiRevealedKey = '';
        pane.querySelectorAll('.ai-profile-item').forEach((el) => {
          el.classList.toggle('active', el.dataset.aiId === p.id);
        });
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
    clearAiInvalidMarks();
    const has = !!p;
    ['aiName', 'aiServiceType', 'aiBaseUrl', 'aiApiKey', 'aiModel', 'aiImageBaseUrl', 'aiImageModel', 'aiImageApiKey',
      'aiRevealKeyBtn', 'aiCopyKeyBtn', 'aiProbeModelsBtn', 'aiTestBtn', 'aiSaveBtn', 'aiDeleteBtn'].forEach((id) => {
      $(id).disabled = !has;
    });
    if ($('aiSetDefaultBtn')) {
      const firstConfigured = state.aiProfiles.find((x) => x.configured && !x.isNew);
      $('aiSetDefaultBtn').disabled = !has || !!p.isNew || !p.configured || (!!firstConfigured && firstConfigured.id === p.id);
    }
    if (!has) {
      $('aiName').value = '';
      $('aiBaseUrl').value = '';
      $('aiApiKey').value = '';
      $('aiModel').value = '';
      $('aiImageBaseUrl').value = '';
      $('aiImageModel').value = '';
      $('aiImageApiKey').value = '';
      $('aiModelChips').innerHTML = '';
      updateAiKeyPlaceholder();
      setAiStatus('点击「＋ 新增 API 配置」或上方快捷预设开始配置 AI 模型。');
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
    updateAiKeyPlaceholder();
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
    const logKey = state.logLevel + '|' + q + '|' + state.logs.length + '|' + (state.logs[state.logs.length - 1] || '');
    if (logKey === renderKeys.logs && viewer.childElementCount > 0) return;
    renderKeys.logs = logKey;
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
      state.safeMode = data.safeMode || null;
      state.bgCompat = data.windowsBackgroundCompat || null;
      state.diagnostics = data.diagnostics || '';
      if (!state.selectedWallpaperId && state.wallpapers.length > 0) {
        state.selectedWallpaperId = state.wallpapers[0].id;
      }
      renderRuntimePill();
      renderSafeModeBanner();
      renderBgCompatBanner();
      renderMonitorSelects();
      renderWallpaperChips();
      renderWallpapers();
      renderWidgetChips();
      renderWidgets();
      renderPerformance();
    } catch (err) {
      toast(err.message || '加载状态失败', 'err');
    } finally {
      notifyUiReadyOnce();
      prewarmSecondaryTabsOnce();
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

  async function loadAiProfiles(silent = false) {
    if (silent && state.aiProfiles.some((p) => p.isNew)) return;
    try {
      const data = await rpc('listAiProfiles');
      const fetched = data.profiles || [];
      const pendingDrafts = state.aiProfiles.filter((p) => p.isNew && !fetched.some((f) => f.id === p.id));
      state.aiProfiles = fetched.concat(pendingDrafts);
      if (!state.selectedAiId || !state.aiProfiles.some((p) => p.id === state.selectedAiId)) {
        state.selectedAiId = state.aiProfiles.length > 0 ? state.aiProfiles[0].id : '';
      }
      renderAiList();
      const selected = state.aiProfiles.find((p) => p.id === state.selectedAiId) || null;
      if (!silent || !selected || !selected.isNew) fillAiForm(selected);
    } catch (err) {
      if (!silent) toast(err.message, 'err');
    }
  }

  async function loadSkills(silent = false) {
    try {
      const data = await rpc('getSkillsContent', { domain: state.skillDomain });
      state.skillData = data;
      $('skillPromptBox').textContent = data.prompt || '';
      $('skillInstallBox').textContent = data.install || '';
      $('skillSpecBox').textContent = data.spec || '';
    } catch (err) {
      if (!silent) toast(err.message, 'err');
    }
  }

  async function loadLogs(silent = false) {
    try {
      const data = await rpc('getLogs');
      state.logs = data.lines || [];
      state.logsPath = data.path || 'desktop-debug.log';
      $('logsPathText').textContent = state.logsPath;
      renderLogs();
    } catch (err) {
      if (!silent) toast(err.message, 'err');
    }
  }

  async function loadAbout(silent = false) {
    try {
      const info = await rpc('getAboutInfo');
      state.about = info;
      if (info.language && info.language !== state.lang) {
        applyLanguage(info.language);
      }
      $('aboutVersionLine').textContent = `v${info.version || '0.1.3'} · ${info.company || 'GoodLoongStudio'}`;
      $('aboutArchBadge').textContent = info.arch || 'x64';
      const isEn = state.lang === 'en-US';
      $('aboutCrashBadge').textContent = isEn ? `Crash dumps: ${info.crashCount || 0}` : `崩溃转储: ${info.crashCount || 0}`;
      $('aboutMountBadge').textContent = isEn ? `External mounts: ${info.externalMountsCount || 0}` : `外部挂载: ${info.externalMountsCount || 0}`;
      if ($('aboutBackupBadge')) {
        const days = Number(info.backupCount) || 0;
        const latest = info.latestBackupDate ? ` · ${info.latestBackupDate}` : '';
        $('aboutBackupBadge').textContent = isEn ? `Backups: ${days}d${latest}` : `配置备份: ${days} 天${latest}`;
      }
      $('aboutLogsDir').textContent = info.logsDir || '—';
      $('aboutCrashesDir').textContent = info.crashesDir || '—';
    } catch (err) {
      if (!silent) toast(err.message, 'err');
    }
  }

  async function exportDiagnostics() {
    const btns = [$('exportDiagBtn'), $('aboutExportSecondaryBtn')].filter(Boolean);
    btns.forEach((b) => { b.disabled = true; });
    try {
      const res = await rpc('exportDiagnostics');
      state.lastDiagZip = res.path || '';
      const kb = Math.max(1, Math.round((res.sizeBytes || 0) / 1024));
      $('diagExportText').textContent = `${res.path} (${kb} KB · ${res.fileCount || 0} files)`;
      $('diagExportResult').hidden = false;
      toast(state.lang === 'en-US' ? 'Redacted diagnostics exported' : '已导出脱敏诊断包', 'ok');
    } catch (err) {
      toast(err.message, 'err');
    } finally {
      btns.forEach((b) => { b.disabled = false; });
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

    document.querySelectorAll('.lang-btn').forEach((btn) => {
      btn.addEventListener('click', () => {
        applyLanguage(btn.dataset.langChoice);
        rpc('setLanguage', { language: btn.dataset.langChoice }).catch(() => {});
        if (state.tab === 'about' && state.about) loadAbout();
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
    $('inspectorMonitor').addEventListener('change', (e) => {
      state.selectedMonitorId = e.target.value;
      renderMonitorSelects();
    });
    const triggerIdentify = async () => {
      try {
        const res = await rpc('identifyMonitors');
        const cnt = (res && res.count) || state.monitors.length || 1;
        toast(state.lang === 'en-US' ? `Identified ${cnt} display(s)` : `已在 ${cnt} 块显示器上显示屏幕编号`, 'ok');
      } catch (err) {
        toast(err.message || '标识屏幕失败', 'err');
      }
    };
    if ($('openMonitorModalBtn')) {
      $('openMonitorModalBtn').addEventListener('click', openMonitorModal);
    }
    if ($('monitorGlobalBtn')) {
      $('monitorGlobalBtn').addEventListener('click', () => {
        const modal = $('monitorModal');
        if (modal && !modal.hidden) state.pendingMonitorId = '';
        else state.selectedMonitorId = '';
        renderMonitorSelects();
      });
    }
    if ($('monitorModalConfirmBtn')) {
      $('monitorModalConfirmBtn').addEventListener('click', () => {
        if (state.pendingMonitorId !== null) {
          state.selectedMonitorId = state.pendingMonitorId;
          state.pendingMonitorId = null;
        }
        closeModal('monitorModal');
        renderMonitorSelects();
      });
    }
    if ($('identifyMonitorsBtn')) $('identifyMonitorsBtn').addEventListener('click', triggerIdentify);
    if ($('perfIdentifyMonitorsBtn')) $('perfIdentifyMonitorsBtn').addEventListener('click', triggerIdentify);
    document.querySelectorAll('#perfLayoutPills button, #modalLayoutPills button').forEach((btn) => {
      btn.addEventListener('click', () => {
        const layout = btn.dataset.layout;
        $('perfLayout').value = layout;
        if ($('quickLayoutSelect')) $('quickLayoutSelect').value = layout;
        savePerformance({ layout });
      });
    });
    if ($('bgCompatSettingsBtn')) {
      $('bgCompatSettingsBtn').addEventListener('click', () => {
        rpc('openWindowsBackgroundSettings').catch((e) => toast(e.message, 'err'));
      });
    }
    if ($('bgCompatCloseBtn')) {
      $('bgCompatCloseBtn').addEventListener('click', async () => {
        state.bgCompatSessionClosed = true;
        const dontRemind = $('bgCompatDontRemind') && $('bgCompatDontRemind').checked;
        if (dontRemind) {
          try {
            state.bgCompat = await rpc('dismissBackgroundCompatWarning', { dismissed: true });
          } catch {}
        }
        renderBgCompatBanner();
      });
    }
    if ($('safeModeRestoreBtn')) {
      $('safeModeRestoreBtn').addEventListener('click', async () => {
        try {
          await rpc('exitSafeMode', { restore: true });
          toast(state.lang === 'en-US' ? 'Exited safe mode and restored wallpaper' : '已退出安全模式并尝试恢复上次壁纸', 'ok');
          await loadBootstrap();
        } catch (err) {
          toast(err.message || '恢复失败', 'err');
        }
      });
    }
    if ($('safeModeDismissBtn')) {
      $('safeModeDismissBtn').addEventListener('click', async () => {
        try {
          await rpc('exitSafeMode', { restore: false });
          toast(state.lang === 'en-US' ? 'Exited safe mode' : '已退出安全模式，可重新选择壁纸', 'ok');
          await loadBootstrap();
        } catch (err) {
          toast(err.message || '操作失败', 'err');
        }
      });
    }
    if ($('aboutOpenBackupsBtn')) {
      $('aboutOpenBackupsBtn').addEventListener('click', () => {
        rpc('openConfigBackupsFolder').catch((e) => toast(e.message, 'err'));
      });
    }
    window.addEventListener('focus', async () => {
      if (!hasHost()) return;
      try {
        const compat = await rpc('getWindowsBackgroundCompat');
        state.bgCompat = compat;
        renderBgCompatBanner();
      } catch {}
    });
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

    // Performance & General
    $('savePerfBtn').addEventListener('click', () => savePerformance());
    if ($('perfAutoStart')) {
      $('perfAutoStart').addEventListener('change', async (e) => {
        const next = !!e.target.checked;
        try {
          const res = await rpc('setAutoStart', { enabled: next });
          if (state.perf) state.perf.autoStart = !!res.autoStart;
          toast(res.autoStart ? '已开启开机自动启动' : '已关闭开机自动启动', 'ok');
        } catch (err) {
          e.target.checked = !next;
          toast(err.message || '修改开机启动失败', 'err');
        }
      });
    }
    if ($('perfWinStartupBtn')) {
      $('perfWinStartupBtn').addEventListener('click', () => rpc('openWindowsStartupSettings').catch((e) => toast(e.message, 'err')));
    }
    if ($('perfOnboardingBtn')) {
      $('perfOnboardingBtn').addEventListener('click', () => rpc('openOnboarding').catch((e) => toast(e.message, 'err')));
    }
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
    $('newAiProfileBtn').addEventListener('click', () => startNewAiDraft());
    if ($('newAiProfileListBtn')) {
      $('newAiProfileListBtn').addEventListener('click', () => startNewAiDraft());
    }
    document.querySelectorAll('#aiPresetBar [data-ai-preset]').forEach((btn) => {
      btn.addEventListener('click', () => applyAiPreset(btn.dataset.aiPreset));
    });
    $('aiServiceType').addEventListener('change', () => {
      if ($('aiServiceType').value === 'Ollama Local' && !$('aiBaseUrl').value.trim()) {
        $('aiBaseUrl').value = 'http://127.0.0.1:11434/v1';
      }
      updateAiKeyPlaceholder();
      const cur = state.aiProfiles.find((p) => p.id === state.selectedAiId);
      if (cur && cur.isNew) {
        cur.serviceType = $('aiServiceType').value;
        cur.baseUrl = $('aiBaseUrl').value.trim();
      }
    });
    ['aiName', 'aiBaseUrl', 'aiModel'].forEach((id) => {
      $(id).addEventListener('input', () => {
        $(id).classList.remove('input-invalid');
        if (id === 'aiBaseUrl') updateAiKeyPlaceholder();
        const cur = state.aiProfiles.find((p) => p.id === state.selectedAiId);
        if (cur && cur.isNew) {
          if (id === 'aiName') cur.name = $('aiName').value;
          if (id === 'aiBaseUrl') cur.baseUrl = $('aiBaseUrl').value;
          if (id === 'aiModel') cur.model = $('aiModel').value;
          renderAiList();
        }
      });
    });
    $('aiApiKey').addEventListener('input', () => $('aiApiKey').classList.remove('input-invalid'));
    $('aiModel').addEventListener('keydown', (e) => {
      if (e.key === 'Enter' && !$('aiSaveBtn').disabled) {
        e.preventDefault();
        $('aiSaveBtn').click();
      }
    });
    $('aiFormCard').addEventListener('keydown', (e) => {
      if (e.key === 'Enter' && (e.ctrlKey || e.metaKey) && !$('aiSaveBtn').disabled) {
        e.preventDefault();
        $('aiSaveBtn').click();
      }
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
          if (res.hasKey && res.masked) {
            toast(`已安全保存（${res.masked}），不回显明文；如需更换请直接输入新 Key`);
          } else {
            toast('当前配置尚未保存 API Key', 'err');
          }
        } catch (err) {
          toast(err.message, 'err');
        }
        return;
      }
      input.type = 'text';
      $('aiRevealKeyBtn').textContent = '隐藏';
    });
    $('aiCopyKeyBtn').addEventListener('click', async () => {
      const key = $('aiApiKey').value;
      if (key === '************************' && state.selectedAiId) {
        toast('出于安全考虑，已保存的 API Key 不支持导出明文，如需更换请直接输入新 Key');
        return;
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
          serviceType: $('aiServiceType').value,
          baseUrl: $('aiBaseUrl').value.trim(),
          apiKey: sanitizeApiKeyInput($('aiApiKey').value),
        });
        state.aiProbedModels = res.models || [];
        renderAiModelChips();
        if (!$('aiModel').value.trim() && res.recommendedModel) {
          $('aiModel').value = res.recommendedModel;
        }
        setAiStatus(res.message || `探测到 ${state.aiProbedModels.length} 个模型`, 'ok');
      } catch (err) {
        setAiStatus(err.message, 'err');
        toast(err.message, 'err');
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
          serviceType: $('aiServiceType').value,
          baseUrl: $('aiBaseUrl').value.trim(),
          apiKey: sanitizeApiKeyInput($('aiApiKey').value),
          model: $('aiModel').value.trim(),
        });
        if (res.models && res.models.length) {
          state.aiProbedModels = res.models;
          renderAiModelChips();
        }
        setAiStatus(res.message || '连接正常', 'ok');
      } catch (err) {
        setAiStatus(err.message, 'err');
        toast(err.message, 'err');
      } finally {
        $('aiTestBtn').disabled = false;
      }
    });
    if ($('aiSetDefaultBtn')) {
      $('aiSetDefaultBtn').addEventListener('click', async () => {
        if (!state.selectedAiId) return;
        try {
          const res = await rpc('setDefaultAiProfile', { id: state.selectedAiId });
          toast(res.message || '已设为默认 API 配置', 'ok');
          await loadAiProfiles();
        } catch (err) {
          setAiStatus(err.message, 'err');
          toast(err.message, 'err');
        }
      });
    }
    $('aiSaveBtn').addEventListener('click', async () => {
      clearAiInvalidMarks();
      const name = $('aiName').value.trim();
      const serviceType = $('aiServiceType').value;
      const baseUrl = $('aiBaseUrl').value.trim();
      const apiKey = sanitizeApiKeyInput($('aiApiKey').value);
      const model = $('aiModel').value.trim();
      const needsKey = !isLocalAiEndpoint(baseUrl, serviceType);
      const failField = (fieldId, msg) => {
        const el = $(fieldId);
        if (el) {
          el.classList.add('input-invalid');
          el.focus();
        }
        setAiStatus(msg, 'err');
        toast(msg, 'err');
        const banner = $('aiStatusBanner');
        if (banner && banner.scrollIntoView) banner.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
      };
      if (!baseUrl) { failField('aiBaseUrl', '请输入 Base URL（或点击上方快捷预设）。'); return; }
      if (needsKey && !apiKey) { failField('aiApiKey', '请输入 API Key（本地 Ollama 无需填写）。'); return; }
      if (!model) { failField('aiModel', '请输入 Model，或点击「探测模型」。'); return; }

      const targetId = state.selectedAiId || ('custom-' + Date.now());
      const saveBtn = $('aiSaveBtn');
      const prevText = saveBtn.textContent;
      saveBtn.disabled = true;
      saveBtn.textContent = '保存中…';
      try {
        const res = await rpc('saveAiProfile', {
          id: targetId,
          name,
          serviceType,
          baseUrl,
          apiKey,
          model,
          imageBaseUrl: $('aiImageBaseUrl').value.trim(),
          imageModel: $('aiImageModel').value.trim(),
          imageApiKey: sanitizeApiKeyInput($('aiImageApiKey').value),
        });
        const savedId = (res && res.id) || targetId;
        state.aiProfiles = state.aiProfiles.filter((p) => p.id !== targetId && p.id !== savedId);
        state.selectedAiId = savedId;
        renderKeys.aiList = '';
        setAiStatus(res.message || '配置已保存', 'ok');
        toast('AI 配置已保存', 'ok');
        await loadAiProfiles();
      } catch (err) {
        setAiStatus(err.message, 'err');
        toast(err.message, 'err');
        const banner = $('aiStatusBanner');
        if (banner && banner.scrollIntoView) banner.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
      } finally {
        saveBtn.disabled = false;
        saveBtn.textContent = prevText;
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

    // About & Diagnostics
    $('exportDiagBtn').addEventListener('click', exportDiagnostics);
    $('aboutExportSecondaryBtn').addEventListener('click', exportDiagnostics);
    $('aboutOpenLogsBtn').addEventListener('click', () => rpc('openLogsFolder').catch((e) => toast(e.message, 'err')));
    $('diagRevealBtn').addEventListener('click', () => {
      if (state.lastDiagZip) rpc('openDiagnosticFile', { path: state.lastDiagZip }).catch((e) => toast(e.message, 'err'));
    });
    $('aboutPrivacyBtn').addEventListener('click', () => rpc('openLocalDoc', { doc: 'privacy' }).catch((e) => toast(e.message, 'err')));
    $('aboutNoticesBtn').addEventListener('click', () => rpc('openLocalDoc', { doc: 'notices' }).catch((e) => toast(e.message, 'err')));
    $('aboutOnboardingBtn').addEventListener('click', () => rpc('openOnboarding').catch((e) => toast(e.message, 'err')));
    $('aboutIssuesBtn').addEventListener('click', () => rpc('openExternalUrl', { url: 'https://github.com/GoodLoongStudio/WhaleDesk/issues' }).catch((e) => toast(e.message, 'err')));
    $('aboutRepoBtn').addEventListener('click', () => rpc('openExternalUrl', { url: 'https://github.com/GoodLoongStudio/WhaleDesk' }).catch((e) => toast(e.message, 'err')));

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

    window.addEventListener('resize', () => {
      const modal = $('monitorModal');
      if ((modal && !modal.hidden) || state.tab === 'performance') {
        requestAnimationFrame(() => renderMonitorSelects());
      }
    });

    // Keyboard shortcuts
    window.addEventListener('keydown', (e) => {
      if (e.key === 'Escape') {
        for (const id of ['confirmModal', 'widgetPresetModal', 'webModal', 'monitorModal']) {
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
  applyLanguage(state.lang);
  wireEvents();
  if (window.__WHALE_INITIAL_TAB__ && VALID_TABS.has(window.__WHALE_INITIAL_TAB__)) {
    switchTab(window.__WHALE_INITIAL_TAB__);
  }
  if (hasHost()) {
    loadBootstrap();
  } else {
    renderWallpaperChips();
    renderWidgetChips();
  }
})();
