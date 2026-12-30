(() => {
  const tabs = [...document.querySelectorAll('.mode-tabs [role="tab"]')];
  const panel = document.getElementById('demo-panel');
  const frame = document.getElementById('airkeys-demo');
  if (!tabs.length || !panel || !frame) return;
  let current = 'remote';

  function selectMode(mode, focus = false, notify = true) {
    const selected = tabs.find(tab => tab.dataset.mode === mode);
    if (!selected) return false;
    current = mode;
    const open = document.getElementById('open-demo');
    if (open) open.href = 'demo/index.html?mode=' + encodeURIComponent(mode);
    tabs.forEach(tab => {
      const active = tab === selected;
      tab.setAttribute('aria-selected', String(active));
      tab.tabIndex = active ? 0 : -1;
    });
    panel.setAttribute('aria-labelledby', selected.id);
    if (notify) frame.contentWindow?.postMessage({ type: 'airkeys-demo-mode', mode }, location.origin);
    if (focus) selected.focus();
    return true;
  }

  function selectFromHash() {
    const match = location.hash.match(/^#mode-(.+)$/);
    if (match && selectMode(match[1])) document.getElementById('controls')?.scrollIntoView();
  }

  tabs.forEach((tab, index) => {
    tab.addEventListener('click', () => selectMode(tab.dataset.mode));
    tab.addEventListener('keydown', event => {
      let next;
      if (event.key === 'ArrowRight') next = (index + 1) % tabs.length;
      else if (event.key === 'ArrowLeft') next = (index + tabs.length - 1) % tabs.length;
      else if (event.key === 'Home') next = 0;
      else if (event.key === 'End') next = tabs.length - 1;
      else return;
      event.preventDefault();
      selectMode(tabs[next].dataset.mode, true);
    });
  });
  document.querySelectorAll('[data-mode-link]').forEach(link => {
    link.addEventListener('click', () => selectMode(link.dataset.modeLink));
  });
  frame.addEventListener('load', () => selectMode(current));
  window.addEventListener('message', event => {
    if (event.source === frame.contentWindow && event.origin === location.origin &&
        event.data?.type === 'airkeys-demo-selected') selectMode(event.data.mode, false, false);
  });
  selectMode('remote');
  selectFromHash();
  window.addEventListener('hashchange', selectFromHash);
})();
