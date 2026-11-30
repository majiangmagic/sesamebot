/* SesameBot 控制台前端：原生 JS，无构建依赖 */

(function () {
  'use strict';

  var state = {
    view: 'status',
    activeSession: '',
    personaName: '',
    personaList: [],
    logTimer: null,
    statusTimer: null
  };

  var VIEW_TITLES = {
    status: '状态总览',
    sessions: '会话记录',
    tools: '插件与工具',
    memes: '表情库',
    memory: '长期记忆',
    logs: '运行日志',
    settings: '设置'
  };

  // 统一取接口，失败统一抛出便于上层提示
  function api(path, options) {
    var opts = options || {};
    return fetch(path, {
      method: opts.method || 'GET',
      headers: { 'Content-Type': 'application/json' },
      body: opts.body ? JSON.stringify(opts.body) : undefined
    }).then(function (response) {
      return response.text().then(function (text) {
        var data = null;
        try {
          data = text ? JSON.parse(text) : null;
        } catch (error) {
          data = { raw: text };
        }
        if (!response.ok) {
          var message = (data && data.error) || ('HTTP ' + response.status);
          throw new Error(message);
        }
        return data;
      });
    });
  }

  function text(id, value) {
    var node = document.getElementById(id);
    if (node) {
      node.textContent = value;
    }
  }

  function formatUptime(seconds) {
    if (!seconds && seconds !== 0) {
      return '—';
    }
    var total = Math.floor(seconds);
    var hours = Math.floor(total / 3600);
    var minutes = Math.floor((total % 3600) / 60);
    var secs = total % 60;
    if (hours > 0) {
      return hours + ' 小时 ' + minutes + ' 分';
    }
    if (minutes > 0) {
      return minutes + ' 分 ' + secs + ' 秒';
    }
    return secs + ' 秒';
  }

  function formatTime(unixSeconds) {
    if (!unixSeconds) {
      return '—';
    }
    var date = new Date(unixSeconds * 1000);
    var pad = function (value) {
      return value < 10 ? '0' + value : '' + value;
    };
    return date.getFullYear() + '-' + pad(date.getMonth() + 1) + '-' + pad(date.getDate()) +
      ' ' + pad(date.getHours()) + ':' + pad(date.getMinutes());
  }

  /* ---------- 视图切换 ---------- */

  function switchView(view) {
    state.view = view;
    document.querySelectorAll('.nav-item').forEach(function (button) {
      button.classList.toggle('active', button.dataset.view === view);
    });
    document.querySelectorAll('.view').forEach(function (section) {
      section.classList.toggle('hidden', section.id !== 'view-' + view);
    });
    text('viewTitle', VIEW_TITLES[view] || 'SesameBot');

    if (view === 'sessions') {
      loadSessions();
    } else if (view === 'tools') {
      loadTools();
    } else if (view === 'memes') {
      loadMemes();
    } else if (view === 'memory') {
      loadMemory();
    } else if (view === 'logs') {
      loadLogs();
      startLogTimer();
    } else if (view === 'settings') {
      loadPersonas();
    } else {
      loadStatus();
    }

    if (view !== 'logs') {
      stopLogTimer();
    }
  }

  /* ---------- 状态 ---------- */

  function loadStatus() {
    return api('/api/status').then(function (data) {
      var dot = document.getElementById('connDot');
      var connected = !!data.connected;
      if (dot) {
        dot.className = 'dot ' + (connected ? 'ok' : 'err');
      }
      text('connText', connected ? '已连接协议端' : (data.transportState === 'listening' ? '等待协议端连接' : '未连接'));
      text('uptimeText', '运行 ' + formatUptime(data.uptimeSeconds));
      text('modelText', '模型 ' + (data.model || '—'));
      text('accountText', '连接 ' + (data.connections || 0) + ' 个');

      text('statConnected', connected ? '正常' : '断开');
      text('statConnections', String(data.connections || 0));
      text('statTools', (data.toolCount || 0) + ' / ' + (data.pluginCount || 0));
      text('statSessions', String(data.sessionCount || 0));

      text('kvPersona', data.persona ? (data.persona + (data.personaLoaded ? '' : '（回退文本）')) : '未加载');
      text('kvModel', data.model || '—');
      text('kvVision', data.visionModel || '—');
      text('kvWake', (data.wakeWords && data.wakeWords.length) ? data.wakeWords.join('、') : '仅 @ 与引用');
      text('kvWindow', (data.continuationWindowSeconds || 0) + ' 秒');
      text('kvKey', data.apiKeyConfigured ? '已配置' : '未配置');
    }).catch(function (error) {
      var dot = document.getElementById('connDot');
      if (dot) {
        dot.className = 'dot err';
      }
      text('connText', '接口不可用：' + error.message);
    });
  }

  function loadPersonaCards() {
    return api('/api/personas').then(function (data) {
      var container = document.getElementById('personaList');
      if (!container) {
        return;
      }
      container.innerHTML = '';
      (data.items || []).forEach(function (card) {
        var chip = document.createElement('div');
        chip.className = 'persona-card' + (card.active ? ' active' : '');
        chip.textContent = card.name + (card.active ? ' · 启用中' : '');
        container.appendChild(chip);
      });
      if (!(data.items || []).length) {
        container.innerHTML = '<span class="muted">角色卡目录为空</span>';
      }
    }).catch(function () {});
  }

  /* ---------- 会话 ---------- */

  function loadSessions() {
    return api('/api/sessions').then(function (data) {
      var container = document.getElementById('sessionList');
      if (!container) {
        return;
      }
      container.innerHTML = '';
      var items = data.items || [];
      if (!items.length) {
        container.innerHTML = '<span class="muted">还没有会话记录</span>';
        return;
      }
      items.forEach(function (item) {
        var row = document.createElement('div');
        row.className = 'list-item' + (item.sessionId === state.activeSession ? ' active' : '');
        row.innerHTML =
          '<div class="sid"></div><div class="meta"></div>';
        row.querySelector('.sid').textContent = item.sessionId;
        row.querySelector('.meta').textContent =
          (item.turnCount || 0) + ' 轮 · ' + formatTime(item.lastAt) +
          (item.lastText ? ' · ' + item.lastText.slice(0, 24) : '');
        row.addEventListener('click', function () {
          state.activeSession = item.sessionId;
          document.querySelectorAll('#sessionList .list-item').forEach(function (node) {
            node.classList.remove('active');
          });
          row.classList.add('active');
          loadTurns(item.sessionId);
        });
        container.appendChild(row);
      });

      if (!state.activeSession && items.length) {
        state.activeSession = items[0].sessionId;
        loadTurns(items[0].sessionId);
      }
    }).catch(function (error) {
      var container = document.getElementById('sessionList');
      if (container) {
        container.innerHTML = '<span class="muted">读取失败：' + error.message + '</span>';
      }
    });
  }

  function loadTurns(sessionId) {
    text('turnsTitle', '消息 · ' + sessionId);
    return api('/api/turns?sessionId=' + encodeURIComponent(sessionId) + '&limit=80')
      .then(function (data) {
        var container = document.getElementById('turnList');
        if (!container) {
          return;
        }
        container.innerHTML = '';
        (data.items || []).forEach(function (turn) {
          var wrapper = document.createElement('div');
          wrapper.className = 'message ' + (turn.speaker === 'assistant' ? 'assistant' : 'user');
          var who = document.createElement('div');
          who.className = 'who';
          who.textContent = (turn.speaker === 'assistant' ? '机器人' : '用户') +
            ' · ' + formatTime(turn.createdAt);
          var bubble = document.createElement('div');
          bubble.className = 'bubble';
          bubble.textContent = turn.text || '（空）';
          wrapper.appendChild(who);
          wrapper.appendChild(bubble);
          container.appendChild(wrapper);
        });
        if (!(data.items || []).length) {
          container.innerHTML = '<span class="muted">没有记录</span>';
        }
        container.scrollTop = container.scrollHeight;
      }).catch(function () {});
  }

  /* ---------- 插件与工具 ---------- */

  var memeApi = '/api/plugins/meme/';
  var memeToken = new URLSearchParams(window.location.search).get('token');
  var memeEntries = [];
  var memeSearch = document.getElementById('meme-search');
  var memeAnimate = document.getElementById('meme-animate');

  function memeUrl(route, id) {
    var params = new URLSearchParams();
    if (id) params.set('id', id);
    if (memeToken) params.set('token', memeToken);
    var query = params.toString();
    return memeApi + route + (query ? '?' + query : '');
  }

  function renderMeme(entry) {
    var form = document.createElement('form');
    form.className = 'meme-entry';
    var image = document.createElement('img');
    image.loading = 'lazy';
    image.alt = entry.caption || '表情';
    var play = entry.animated && memeAnimate.getAttribute('aria-pressed') === 'true';
    image.src = memeUrl(play ? 'file' : 'thumb', entry.id);
    var meta = document.createElement('small');
    meta.className = 'muted';
    meta.textContent = [entry.category, entry.id, entry.has_vector ? '已索引' : '待索引']
      .filter(Boolean).join(' · ');
    var caption = document.createElement('textarea');
    caption.className = 'textarea';
    caption.setAttribute('aria-label', '表情说明');
    caption.value = entry.caption || '';
    caption.required = true;
    var tags = document.createElement('input');
    tags.className = 'textarea';
    tags.setAttribute('aria-label', '标签');
    tags.placeholder = '标签，以逗号分隔';
    tags.value = (entry.tags || []).join(', ');
    var actions = document.createElement('div');
    actions.className = 'meme-actions';
    var original = document.createElement('a');
    original.className = 'btn';
    original.href = memeUrl('file', entry.id);
    original.target = '_blank';
    original.rel = 'noopener noreferrer';
    original.textContent = entry.animated ? '播放动图' : '原图';
    var save = document.createElement('button');
    save.type = 'submit';
    save.className = 'btn primary';
    save.textContent = '保存';
    var remove = document.createElement('button');
    remove.type = 'button';
    remove.className = 'btn danger';
    remove.textContent = '删除';
    actions.append(original, save, remove);
    form.append(image, meta, caption, tags, actions);

    async function change(route, body) {
      save.disabled = remove.disabled = true;
      try {
        await api(memeUrl(route), { method: 'POST', body: body });
        if (route === 'delete') {
          await loadMemes();
        } else {
          image.alt = caption.value;
          var updated = await api(memeUrl('list'));
          memeEntries = updated.entries;
          var row = updated.entries.find(function (item) { return item.id === entry.id; });
          if (row) {
            meta.textContent = [row.category, row.id, row.has_vector ? '已索引' : '待索引']
              .filter(Boolean).join(' · ');
          }
          text('meme-status', '已保存 · ' + updated.with_vector + '/' + updated.total + ' 张已索引');
        }
      } catch (error) {
        text('meme-status', error.message);
      } finally {
        save.disabled = remove.disabled = false;
      }
    }
    form.addEventListener('submit', function (event) {
      event.preventDefault();
      change('update', { id: entry.id, caption: caption.value, tags: tags.value });
    });
    remove.addEventListener('click', function () {
      if (window.confirm('删除这张表情？')) {
        change('delete', { id: entry.id });
      }
    });
    return form;
  }

  function renderMemeList() {
    var query = memeSearch.value.trim().toLowerCase();
    var grid = document.getElementById('meme-list');
    grid.replaceChildren();
    memeEntries.filter(function (entry) {
      var searchable = [entry.caption, entry.id].concat(entry.tags || []).join(' ');
      return searchable.toLowerCase().includes(query);
    }).forEach(function (entry) {
      grid.append(renderMeme(entry));
    });
    if (grid.childElementCount === 0) {
      var empty = document.createElement('p');
      empty.className = 'muted';
      empty.textContent = '没有匹配的表情';
      grid.append(empty);
    }
  }

  async function loadMemes() {
    try {
      var data = await api(memeUrl('list'));
      memeEntries = data.entries;
      renderMemeList();
      text('meme-status', data.total + ' 张表情 · ' + data.with_vector + ' 张已索引');
    } catch (error) {
      text('meme-status', error.message);
    }
  }

  memeSearch.addEventListener('input', renderMemeList);
  memeAnimate.addEventListener('click', function () {
    var enabled = memeAnimate.getAttribute('aria-pressed') === 'true';
    memeAnimate.setAttribute('aria-pressed', String(!enabled));
    memeAnimate.textContent = enabled ? '播放动图' : '暂停动图';
    renderMemeList();
  });
  document.getElementById('meme-refresh').addEventListener('click', loadMemes);

  document.getElementById('meme-reindex').addEventListener('click', async function (event) {
    var button = event.currentTarget;
    button.disabled = true;
    text('meme-status', '正在补齐向量…');
    try {
      var result = await api(memeUrl('reindex'), { method: 'POST' });
      await loadMemes();
      text('meme-status', '已补齐 ' + result.embedded + ' 张 · 库存 ' + result.total + ' 张');
    } catch (error) {
      text('meme-status', error.message);
    } finally {
      button.disabled = false;
    }
  });

  var memoryPage = 0;
  var memoryPageSize = 25;
  var memoryRequest = 0;
  var memoryKind = document.getElementById('memory-kind');
  var memoryQuery = document.getElementById('memory-query');
  var memoryGroup = document.getElementById('memory-group');
  var memoryList = document.getElementById('memory-list');
  var memoryPrev = document.getElementById('memory-prev');
  var memoryNext = document.getElementById('memory-next');

  function memoryUrl(route, params) {
    var query = new URLSearchParams(params || {});
    if (memeToken) query.set('token', memeToken);
    return '/api/plugins/memory/' + route + (query.size ? '?' + query.toString() : '');
  }

  function memoryRow(label, content) {
    var row = document.createElement('article');
    row.className = 'memory-row';
    var title = document.createElement('strong');
    title.textContent = label;
    var body = document.createElement('p');
    body.textContent = content;
    row.append(title, body);
    memoryList.append(row);
    return row;
  }

  function memoryAction(row, label, route, body, confirmation) {
    var button = document.createElement('button');
    button.type = 'button';
    button.className = 'btn' + (confirmation ? ' danger' : '');
    button.textContent = label;
    button.onclick = async function () {
      if (confirmation && !window.confirm(confirmation)) return;
      button.disabled = true;
      text('memory-status', label + '中…');
      try {
        await api(memoryUrl(route), { method: 'POST', body: body });
        await loadMemory();
      } catch (error) {
        text('memory-status', error.message);
      } finally {
        button.disabled = false;
      }
    };
    row.append(button);
  }

  function renderMemoryRecord(type, entry) {
    var row;
    if (type === 'persons') {
      row = memoryRow((entry.name || '未命名') + ' · ' + entry.qq, entry.profile || '');
      memoryAction(row, '重建人物档案', 'rebuild_person', { qq: entry.qq });
      memoryAction(row, '删除', 'delete_person', { qq: entry.qq }, '删除人物及相关关系？');
    } else if (type === 'events') {
      row = memoryRow([formatTime(entry.created_at), '重要度 ' + entry.importance,
        entry.indexed ? '' : '待索引'].filter(Boolean).join(' · '), entry.text);
      memoryAction(row, '删除', 'delete_event', { id: String(entry.id) }, '删除这条事件？');
    } else {
      row = memoryRow((entry.title || '无标题') + ' · ' + formatTime(entry.watched_at),
        [entry.summary, entry.link].filter(Boolean).join('\n'));
      memoryAction(row, '删除', 'delete_video', { id: String(entry.id) }, '删除这条视频记忆？');
    }
  }

  function renderMemoryRelations(graph, needle) {
    var names = new Map(graph.nodes.map(function (person) { return [person.qq, person.name]; }));
    var kinds = { close: '亲近', admin: '管理', hate: '讨厌' };
    graph.edges.slice().sort(function (a, b) { return b.weight - a.weight; }).forEach(function (edge) {
      var endpoints = [edge.a, edge.b].map(function (qq) {
        return [names.get(qq), qq].filter(Boolean).join(' ');
      });
      var relation = (kinds[edge.kind] || edge.kind) + ' · ' + edge.weight;
      if ((endpoints.join(' ') + ' ' + relation).toLowerCase().includes(needle.toLowerCase())) {
        memoryRow(endpoints.join(edge.kind === 'admin' ? ' → ' : ' ↔ '), relation);
      }
    });
  }

  async function loadMemory() {
    var type = memoryKind.value;
    var ticket = ++memoryRequest;
    var paged = type !== 'graph' && type !== 'recall';
    document.getElementById('memory-pages').classList.toggle('hidden', !paged);
    memoryGroup.classList.toggle('hidden', type !== 'recall');
    memoryQuery.placeholder = type === 'recall' ? '想回忆什么' : '筛选记录';
    text('memory-status', '读取中…');
    var params = { q: memoryQuery.value.trim(), group: memoryGroup.value.trim(),
      offset: memoryPage * memoryPageSize, limit: memoryPageSize };
    try {
      var results = await Promise.all([api(memoryUrl(type, params)), api(memoryUrl('stats'))]);
      if (ticket !== memoryRequest) return;
      var data = results[0], counts = results[1].counts;
      text('memory-stats', [counts.event || 0, counts.person || 0, counts.relation || 0,
        counts.video || 0, counts.pending || 0].map(function (count, index) {
        return count + [' 条事件', ' 个人物', ' 条关系', ' 条视频', ' 条待总结'][index];
      }).join(' · '));
      memoryList.replaceChildren();
      if (type === 'recall') {
        memoryRow('召回结果', data.text);
      } else if (type === 'graph') {
        renderMemoryRelations(data, params.q);
      } else {
        if (!data.rows.length && data.total && memoryPage) {
          memoryPage = Math.max(0, Math.ceil(data.total / memoryPageSize) - 1);
          return loadMemory();
        }
        data.rows.forEach(function (entry) { renderMemoryRecord(type, entry); });
      }
      memoryPrev.disabled = memoryPage === 0;
      memoryNext.disabled = params.offset + memoryPageSize >= data.total;
      text('memory-status', memoryList.childElementCount ? '' : '没有匹配的记录');
    } catch (error) {
      if (ticket === memoryRequest) text('memory-status', error.message);
    }
  }

  function resetMemoryPage() {
    memoryPage = 0;
    loadMemory();
  }
  memoryKind.addEventListener('change', resetMemoryPage);
  document.getElementById('memory-filters').addEventListener('submit', function (event) {
    event.preventDefault();
    resetMemoryPage();
  });
  memoryPrev.addEventListener('click', function () {
    if (memoryPage > 0) memoryPage--;
    loadMemory();
  });
  memoryNext.addEventListener('click', function () {
    memoryPage++;
    loadMemory();
  });
  document.getElementById('memory-reindex').addEventListener('click', async function (event) {
    var button = event.currentTarget;
    button.disabled = true;
    text('memory-status', '正在补齐向量…');
    try {
      var result = await api(memoryUrl('reindex'), { method: 'POST', body: {} });
      await loadMemory();
      text('memory-status', '已补齐 ' + result.indexed + ' 条向量');
    } catch (error) {
      text('memory-status', error.message);
    } finally {
      button.disabled = false;
    }
  });

  function loadTools() {
    Promise.all([api('/api/plugins'), api('/api/tools')]).then(function (results) {
      var pluginBox = document.getElementById('pluginList');
      if (pluginBox) {
        pluginBox.innerHTML = '';
        var plugins = results[0].items || [];
        if (!plugins.length) {
          pluginBox.innerHTML = '<span class="muted">没有加载插件</span>';
        }
        plugins.forEach(function (item) {
          var badge = document.createElement('span');
          badge.className = 'badge';
          badge.textContent = item.name;
          pluginBox.appendChild(badge);
        });
      }

      var toolBox = document.getElementById('toolList');
      if (toolBox) {
        toolBox.innerHTML = '';
        var tools = results[1].items || [];
        if (!tools.length) {
          toolBox.innerHTML = '<span class="muted">没有注册工具</span>';
        }
        tools.forEach(function (tool) {
          var row = document.createElement('div');
          row.className = 'tool-item';
          var name = document.createElement('div');
          name.className = 'tool-name';
          name.textContent = tool.name;
          var desc = document.createElement('div');
          desc.className = 'tool-desc';
          desc.textContent = (tool.description || '').split('\n')[0];
          row.appendChild(name);
          row.appendChild(desc);
          toolBox.appendChild(row);
        });
      }
    }).catch(function () {});
  }

  /* ---------- 日志 ---------- */

  function loadLogs() {
    return api('/api/logs?lines=150').then(function (data) {
      var node = document.getElementById('logText');
      if (node) {
        node.textContent = data.text || '';
        node.scrollTop = node.scrollHeight;
      }
    }).catch(function (error) {
      text('logText', '读取失败：' + error.message);
    });
  }

  function startLogTimer() {
    stopLogTimer();
    state.logTimer = setInterval(function () {
      var auto = document.getElementById('autoRefresh');
      if (auto && auto.checked) {
        loadLogs();
      }
    }, 3000);
  }

  function stopLogTimer() {
    if (state.logTimer) {
      clearInterval(state.logTimer);
      state.logTimer = null;
    }
  }

  /* ---------- 设置 ---------- */

  function loadPersonas() {
    return api('/api/personas').then(function (data) {
      var container = document.getElementById('personaCardList');
      if (!container) {
        return;
      }
      container.innerHTML = '';

      var items = data.items || [];
      if (!items.length) {
        container.innerHTML = '<span class="muted">目录里还没有角色卡</span>';
        return;
      }

      items.forEach(function (card) {
        var row = document.createElement('div');
        row.className = 'list-item' + (card.active ? ' active' : '');
        var name = document.createElement('div');
        name.className = 'name';
        name.textContent = card.name + (card.active ? ' · 启用中' : '');
        var preview = document.createElement('div');
        preview.className = 'preview';
        preview.textContent = card.preview || '（空）';
        row.appendChild(name);
        row.appendChild(preview);
        row.addEventListener('click', function () {
          document.querySelectorAll('#personaCardList .list-item').forEach(function (node) {
            node.classList.remove('selected');
          });
          row.classList.add('selected');
          openPersona(card.name);
        });
        container.appendChild(row);
      });

      if (!state.personaName && items.length) {
        var active = items.filter(function (item) { return item.active; })[0] || items[0];
        openPersona(active.name);
      }
    }).catch(function (error) {
      var container = document.getElementById('personaCardList');
      if (container) {
        container.innerHTML = '<span class="muted">读取失败：' + error.message + '</span>';
      }
    });
  }

  // 打开一张卡，把全文载入编辑器
  function openPersona(name) {
    state.personaName = name;
    return api('/api/persona?name=' + encodeURIComponent(name)).then(function (data) {
      var nameInput = document.getElementById('personaNameInput');
      var content = document.getElementById('personaContent');
      var meta = document.getElementById('personaMeta');
      if (nameInput) { nameInput.value = data.name; }
      if (content) { content.value = data.content; }
      if (meta) {
        meta.textContent = data.sizeBytes + ' 字节' + (data.active ? ' · 启用中' : '');
      }
      setPersonaMsg('', '');
    }).catch(function (error) {
      setPersonaMsg('err', '读取失败：' + error.message);
    });
  }

  function setPersonaMsg(kind, text) {
    var node = document.getElementById('personaEditMsg');
    if (!node) { return; }
    node.className = 'msg ' + (kind || '');
    node.textContent = text || '';
  }

  function savePersona() {
    var nameInput = document.getElementById('personaNameInput');
    var content = document.getElementById('personaContent');
    if (!nameInput || !content) { return; }

    var body = { name: nameInput.value.trim(), content: content.value };
    if (!body.name) {
      setPersonaMsg('err', '名字不能为空');
      return;
    }

    api('/api/persona/save', { method: 'POST', body: body })
      .then(function (data) {
        setPersonaMsg('ok', '已保存 ' + data.sizeBytes + ' 字节' + (data.active ? '（已生效）' : ''));
        loadPersonas();
        loadStatus();
      })
      .catch(function (error) {
        setPersonaMsg('err', '保存失败：' + error.message);
      });
  }

  function createPersona() {
    var nameInput = document.getElementById('personaNameInput');
    var name = prompt('新角色卡的名字（不含扩展名）：');
    if (!name) { return; }

    api('/api/persona/create', {
      method: 'POST',
      body: { name: name, content: '# 人设：' + name + '\n\n在这里写角色的身份、性格与说话方式。' }
    })
      .then(function () {
        if (nameInput) { nameInput.value = name; }
        loadPersonas();
        openPersona(name);
        setPersonaMsg('ok', '已创建，可以开始编辑');
      })
      .catch(function (error) {
        setPersonaMsg('err', '创建失败：' + error.message);
      });
  }

  function activatePersona() {
    var nameInput = document.getElementById('personaNameInput');
    if (!nameInput || !nameInput.value) { return; }

    api('/api/personas/switch', { method: 'POST', body: { name: nameInput.value.trim() } })
      .then(function (data) {
        setPersonaMsg('ok', '已启用「' + data.active + '」');
        loadPersonas();
        loadStatus();
        loadPersonaCards();
      })
      .catch(function (error) {
        setPersonaMsg('err', '切换失败：' + error.message);
      });
  }

  function deletePersona() {
    var nameInput = document.getElementById('personaNameInput');
    if (!nameInput || !nameInput.value) { return; }
    var name = nameInput.value.trim();
    if (!confirm('删除角色卡「' + name + '」？文件会被移除。')) { return; }

    api('/api/persona/delete', { method: 'POST', body: { name: name } })
      .then(function () {
        setPersonaMsg('ok', '已删除');
        state.personaName = '';
        var content = document.getElementById('personaContent');
        if (content) { content.value = ''; }
        loadPersonas();
      })
      .catch(function (error) {
        setPersonaMsg('err', '删除失败：' + error.message);
      });
  }

  function sendMessage() {
    var kind = document.getElementById('sendKind').value;
    var target = document.getElementById('sendTarget').value.trim();
    var body = document.getElementById('sendText').value.trim();
    var message = document.getElementById('sendMsg');

    if (!target || !body) {
      message.className = 'msg err';
      message.textContent = '目标和内容都要填';
      return;
    }

    api('/api/send', { method: 'POST', body: { kind: kind, target: target, text: body } })
      .then(function () {
        message.className = 'msg ok';
        message.textContent = '已发送';
        document.getElementById('sendText').value = '';
      })
      .catch(function (error) {
        message.className = 'msg err';
        message.textContent = '发送失败：' + error.message;
      });
  }

  /* ---------- 启动 ---------- */

  function bindEvents() {
    document.querySelectorAll('.nav-item').forEach(function (button) {
      button.addEventListener('click', function () {
        switchView(button.dataset.view);
      });
    });

    var refresh = document.getElementById('refreshLogs');
    if (refresh) {
      refresh.addEventListener('click', loadLogs);
    }

    var save = document.getElementById('savePersonaBtn');
    if (save) { save.addEventListener('click', savePersona); }

    var create = document.getElementById('newPersonaBtn');
    if (create) { create.addEventListener('click', createPersona); }

    var activate = document.getElementById('activatePersonaBtn');
    if (activate) { activate.addEventListener('click', activatePersona); }

    var remove = document.getElementById('deletePersonaBtn');
    if (remove) { remove.addEventListener('click', deletePersona); }

    var send = document.getElementById('sendBtn');
    if (send) {
      send.addEventListener('click', sendMessage);
    }
  }

  function boot() {
    bindEvents();
    loadStatus();
    loadPersonaCards();
    state.statusTimer = setInterval(function () {
      if (state.view === 'status') {
        loadStatus();
      }
    }, 5000);
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot);
  } else {
    boot();
  }
})();
