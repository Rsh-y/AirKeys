(() => {
  const tabs = [...document.querySelectorAll('.mode-tabs [role="tab"]')];
  const panels = [...document.querySelectorAll('.showcase-panel')];
  if (!tabs.length || tabs.length !== panels.length) return;

  function selectMode(mode, focus = false) {
    const selected = tabs.find(tab => tab.dataset.mode === mode);
    if (!selected) return false;
    tabs.forEach(tab => {
      const active = tab === selected;
      tab.setAttribute('aria-selected', String(active));
      tab.tabIndex = active ? 0 : -1;
    });
    panels.forEach(panel => { panel.hidden = panel.id !== 'mode-' + mode; });
    if (focus) selected.focus();
    return true;
  }

  function selectFromHash() {
    const match = location.hash.match(/^#mode-(.+)$/);
    if (match) selectMode(match[1]);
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
  selectMode('remote');
  selectFromHash();
  window.addEventListener('hashchange', selectFromHash);
})();
