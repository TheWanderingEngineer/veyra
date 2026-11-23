// Reports the content's own size (CSS px) so the test can compare it with the popup window,
// and grows when the button is pressed (by the user or by the test).
function report(label) {
  const rect = document.documentElement.getBoundingClientRect();
  console.log(
    'VEYRA_POPUP_TEST ' + label + ' content=' + Math.ceil(rect.width) + 'x' + Math.ceil(rect.height) +
      ' viewport=' + window.innerWidth + 'x' + window.innerHeight +
      ' scroll=' + document.documentElement.scrollWidth + 'x' + document.documentElement.scrollHeight +
      ' focus=' + document.hasFocus() +
      ' visibility=' + document.visibilityState
  );
}

document.getElementById('grow').addEventListener('click', () => {
  document.body.classList.add('grown');
  const rows = document.getElementById('rows');
  for (let i = 1; i <= 6; i++) {
    const li = document.createElement('li');
    li.textContent = 'Row ' + i;
    rows.appendChild(li);
  }
  // After the next layout.
  requestAnimationFrame(() => setTimeout(() => report('grown'), 0));
});

// Exposed for the test (it runs in the page's main world through the browser process).
window.veyraReport = report;
window.addEventListener('load', () => setTimeout(() => report('loaded'), 0));
document.addEventListener('visibilitychange', () => report('visibility'));
