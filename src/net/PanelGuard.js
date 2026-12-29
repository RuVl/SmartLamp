// Runs in the panel's page before Settings' own script (PanelPage.py puts it there).
//
// A page nobody has touched must not change the lamp. Firefox and what is made from it (Zen)
// remember the sliders of a tab: when the tab was unloaded or closed and comes back, they put
// the old values in and fire "input", as if the owner had moved every slider at once. Settings'
// page sends whatever "input" and "change" tell it, so they do not reach it until somebody has
// pressed something. The page draws its widgets anew when the lamp answers, and with them the
// true values. "click" is for a screen reader, which presses without a pointer or a key.
{
  let touched = false;
  for (const e of ["pointerdown", "keydown", "click"]) addEventListener(e, () => { touched = true; }, true);
  for (const e of ["input", "change"]) addEventListener(e, ev => { if (!touched) ev.stopImmediatePropagation(); }, true);
}
