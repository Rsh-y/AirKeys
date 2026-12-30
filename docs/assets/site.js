const confirmation = document.querySelector('#board-confirm');
const installButton = document.querySelector('#install-button');
confirmation.addEventListener('change', () => {
  installButton.disabled = !confirmation.checked;
});
