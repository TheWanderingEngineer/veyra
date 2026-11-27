// Reports what the page itself sees, so the test can tell "the page asked for dark" from "the browser
// drew it dark": its computed colors and the color-scheme media query.
function report(label) {
  const body = getComputedStyle(document.body);
  const root = getComputedStyle(document.documentElement);
  console.log(
    'VEYRA_POPUP_TEST ' + label +
      ' body-bg=' + body.backgroundColor.replace(/ /g, '') +
      ' root-bg=' + root.backgroundColor.replace(/ /g, '') +
      ' color=' + body.color.replace(/ /g, '') +
      ' color-scheme=' + (root.colorScheme || 'normal').replace(/ /g, '_') +
      ' prefers-dark=' + matchMedia('(prefers-color-scheme: dark)').matches
  );
}
window.veyraReport = report;
window.addEventListener('load', () => setTimeout(() => report('plain'), 0));
