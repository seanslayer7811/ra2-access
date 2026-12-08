using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using ClientGUI;
using DTAClient.DXGUI.Multiplayer;
using DTAClient.Online;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Input;
using Rampastring.XNAUI;
using Rampastring.XNAUI.XNAControls;

namespace RA2Access
{
    /// <summary>
    /// Keyboard navigation over the client's controls. Tab moves between controls of the
    /// current screen, arrows work inside a control, Enter activates.
    /// </summary>
    internal static class Nav
    {
        private const BindingFlags All = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
        private static readonly FieldInfo controlsField = typeof(WindowManager).GetField("Controls", All);
        private static readonly FieldInfo lastClickField = typeof(XNAControl).GetField("timeSinceLastLeftClick", All);
        private static readonly FieldInfo selChangedField = typeof(XNAListBox).GetField("selectedIndexChanged", All);
        private static readonly MethodInfo doKeyDown = typeof(Rampastring.XNAUI.Input.RKeyboard).GetMethod("DoKeyDown", All);

        private static WindowManager wm;
        private static XNAControl scope;          // root of the current screen
        private static string scopeName = "";
        private static XNAControl focus;
        private static List<XNAControl> items = new List<XNAControl>();
        private static List<XNALabel> labels = new List<XNALabel>();

        private static XNAContextMenu menu;
        private static int menuIndex;

        private static XNAControl pendingScope;
        private static int pendingFrames;
        private static int frame;

        // Text box echo
        private static XNATextBox echoBox;
        private static string echoText = "";
        private static int echoPos;

        // Our own key repeat for the arrows
        private static Keys repeatKey = Keys.None;
        private static int repeatAt;

        // Dev pad injection
        private static bool injShift, injCtrl, passThrough;
        private static readonly Queue<string> commands = new Queue<string>();
        private static int commandGap;

        public static bool ReadChat = true;
        private static bool announcedStart;

        // ---------------------------------------------------------------- per frame

        public static void Tick(WindowManager w)
        {
            wm = w;
            frame++;
            if (!announcedStart)
            {
                announcedStart = true;
                Log.Write("first frame");
            }
            DevPadTick();
            TrackMenu();
            TrackScope();
            KeepTextFocus();
            EchoText();
            RepeatTick();
        }

        private static List<XNAControl> RootControls()
        {
            return controlsField?.GetValue(wm) as List<XNAControl> ?? new List<XNAControl>();
        }

        /// <summary>The screen the player is looking at: a modal panel, or the topmost window with controls.</summary>
        private static XNAControl FindScope()
        {
            XNAControl f = wm.FocusedControl;
            if (f != null && f.Visible && f.Enabled) return f;
            List<XNAControl> roots = RootControls();
            for (int i = roots.Count - 1; i >= 0; i--)
            {
                XNAControl r = roots[i];
                if (!r.Visible || !r.Enabled) continue;
                if (r is XNAContextMenu || r is ToolTip) continue;
                if (r.GetType().Name == "TopBar") continue;
                if (r.Alpha <= 0.05f) continue;
                if (HasItems(r)) return r;
            }
            return null;
        }

        private static bool HasItems(XNAControl c)
        {
            if (!c.Visible || !c.Enabled) return false;
            if (Describe.KindOf(c) != Kind.None) return true;
            foreach (XNAControl ch in c.Children)
            {
                if (HasItems(ch)) return true;
            }
            return false;
        }

        private static void TrackScope()
        {
            if (menu != null) return;
            XNAControl s = FindScope();
            if (s == scope)
            {
                pendingScope = null;
                if (scope != null && focus != null && !Describe.Shown(focus))
                {
                    // The focused control went away (screen content changed); land on the first one.
                    Rebuild();
                    focus = items.FirstOrDefault();
                    if (focus != null) SayFocus(false);
                }
                return;
            }
            // Wait a few frames so fades and one-frame flickers do not chatter.
            if (s != pendingScope) { pendingScope = s; pendingFrames = 0; return; }
            if (++pendingFrames < 4) return;
            pendingScope = null;
            scope = s;
            focus = null;
            Rebuild();
            scopeName = ScopeName(scope);
            Log.Write("SCREEN " + scopeName + " (" + (scope == null ? "none" : scope.GetType().Name + " '" + scope.Name + "'") + ") items=" + items.Count);
            if (scope == null) return;
            focus = items.FirstOrDefault();
            var sb = new StringBuilder(scopeName);
            if (IsMessageBox(scope))
            {
                foreach (XNALabel l in labels)
                {
                    string t = Describe.Clean(l.Text);
                    if (t.Length > 0) sb.Append(". ").Append(t);
                }
            }
            if (focus != null) sb.Append(". ").Append(Describe.Line(focus, labels));
            Speech.Say(sb.ToString());
            ClearTextSelectionIfNeeded();
        }

        private static bool IsMessageBox(XNAControl s)
        {
            if (s is XNAMessageBox) return true;
            foreach (XNAControl ch in s.Children)
            {
                if (ch is XNAMessageBox && ch.Visible) return true;
            }
            return false;
        }

        private static string ScopeName(XNAControl s)
        {
            if (s == null) return "";
            XNAControl named = s;
            if (s is DarkeningPanel || string.IsNullOrEmpty(s.Name))
            {
                foreach (XNAControl ch in s.Children)
                {
                    if (ch.Visible && ch.Enabled && !string.IsNullOrEmpty(ch.Name)) { named = ch; break; }
                }
            }
            if (named is XNAMessageBox) return "Message";
            string n = Describe.Pretty(named.Name);
            if (n.Length == 0) n = Describe.Pretty(named.GetType().Name);
            return n;
        }

        /// <summary>Collects the focusable controls of the screen in reading order.</summary>
        private static void Rebuild()
        {
            items = new List<XNAControl>();
            labels = new List<XNALabel>();
            if (scope == null) return;
            var all = new List<XNAControl>();
            Collect(scope, all);
            // Web links (logos, version links) go last so menus read first.
            items.AddRange(all.Where(c => !IsWebLink(c)));
            items.AddRange(all.Where(IsWebLink));
            labels = Describe.Labels(scope);
        }

        private static bool IsWebLink(XNAControl c)
        {
            if (c is XNALinkLabel) return true;
            if (c is XNALinkButton && string.IsNullOrWhiteSpace(c.Text)) return true;
            return false;
        }

        private static void Collect(XNAControl c, List<XNAControl> list)
        {
            if (!c.Visible || !c.Enabled) return;
            Kind k = Describe.KindOf(c);
            if (k != Kind.None)
            {
                list.Add(c);
                return;
            }
            foreach (XNAControl ch in SortedChildren(c)) Collect(ch, list);
        }

        /// <summary>Children in rows from top to bottom, left to right inside a row.</summary>
        private static List<XNAControl> SortedChildren(XNAControl c)
        {
            var kids = c.Children.Where(x => x.Visible && x.Enabled).OrderBy(x => x.Y).ThenBy(x => x.X).ToList();
            var result = new List<XNAControl>();
            int i = 0;
            while (i < kids.Count)
            {
                int top = kids[i].Y;
                var row = new List<XNAControl>();
                while (i < kids.Count && kids[i].Y - top <= 10) row.Add(kids[i++]);
                result.AddRange(row.OrderBy(x => x.X));
            }
            return result;
        }

        private static void ClearTextSelectionIfNeeded()
        {
            if (focus is XNATextBox) wm.SelectedControl = focus;
            else if (wm.SelectedControl is XNATextBox) wm.SelectedControl = null;
        }

        /// <summary>Typing goes to the client's selected control; keep that in step with our focus.</summary>
        private static void KeepTextFocus()
        {
            if (scope == null || menu != null) return;
            XNAControl sel = wm.SelectedControl;
            if (focus is XNATextBox)
            {
                if (sel != focus) wm.SelectedControl = focus;
            }
            else if (sel is XNATextBox)
            {
                wm.SelectedControl = null;
            }
        }

        // ---------------------------------------------------------------- context menus

        private static void TrackMenu()
        {
            XNAContextMenu open = null;
            foreach (XNAControl r in RootControls())
            {
                if (r is XNAContextMenu cm && cm.Visible && cm.Enabled) open = cm;
            }
            if (open == null && scope != null) open = FindOpenMenu(scope);
            if (open == menu) return;
            menu = open;
            if (menu == null)
            {
                if (scope != null) SayFocus(false);
                return;
            }
            menuIndex = NextMenuItem(-1, 1);
            Speech.Say("menu. " + MenuItemText(menuIndex));
        }

        private static XNAContextMenu FindOpenMenu(XNAControl c)
        {
            if (!c.Visible || !c.Enabled) return null;
            if (c is XNAContextMenu cm) return cm;
            foreach (XNAControl ch in c.Children)
            {
                var m = FindOpenMenu(ch);
                if (m != null) return m;
            }
            return null;
        }

        private static int NextMenuItem(int from, int dir)
        {
            int n = menu.Items.Count;
            for (int step = 1; step <= n; step++)
            {
                int i = ((from + dir * step) % n + n) % n;
                if (menu.Items[i].Visible) return i;
            }
            return -1;
        }

        private static string MenuItemText(int i)
        {
            if (menu == null || i < 0 || i >= menu.Items.Count) return "empty";
            var it = menu.Items[i];
            string t = Describe.Clean(it.Text);
            if (!it.Selectable) t += ", unavailable";
            return t;
        }

        private static bool MenuKey(Keys key)
        {
            switch (key)
            {
                case Keys.Up:
                case Keys.Down:
                    menuIndex = NextMenuItem(menuIndex, key == Keys.Down ? 1 : -1);
                    Speech.Say(MenuItemText(menuIndex));
                    return true;
                case Keys.Home:
                    menuIndex = NextMenuItem(-1, 1);
                    Speech.Say(MenuItemText(menuIndex));
                    return true;
                case Keys.End:
                    menuIndex = NextMenuItem(0, -1);
                    Speech.Say(MenuItemText(menuIndex));
                    return true;
                case Keys.Enter:
                case Keys.Space:
                    if (menuIndex >= 0 && menuIndex < menu.Items.Count && menu.Items[menuIndex].Selectable)
                    {
                        var m = menu;
                        int idx = menuIndex;
                        CloseMenu(m);
                        m.Items[idx].SelectAction?.Invoke();
                        RaiseEvent(m, typeof(XNAContextMenu), "OptionSelected", new ContextMenuItemSelectedEventArgs(idx));
                    }
                    return true;
                case Keys.Escape:
                    CloseMenu(menu);
                    return true;
            }
            return key == Keys.Tab || key == Keys.Left || key == Keys.Right;
        }

        private static void CloseMenu(XNAContextMenu m)
        {
            m.Disable();
            if (m.Detached) m.Attach();
        }

        // ---------------------------------------------------------------- keys

        private static bool Shift { get { return injShift || (wm != null && wm.Keyboard.IsShiftHeldDown()); } }
        private static bool Ctrl { get { return injCtrl || (wm != null && wm.Keyboard.IsCtrlHeldDown()); } }
        private static bool Alt { get { return wm != null && wm.Keyboard.IsAltHeldDown(); } }

        /// <summary>Returns true when the mod used the key and the client must not see it.</summary>
        public static bool OnKeyDown(Keys key)
        {
            if (passThrough || wm == null) return false;
            bool used = HandleKey(key);
            if (used && IsRepeatable(key)) { repeatKey = key; repeatAt = Environment.TickCount + 400; }
            return used;
        }

        private static bool IsRepeatable(Keys k)
        {
            return k == Keys.Up || k == Keys.Down || k == Keys.Left || k == Keys.Right || k == Keys.PageUp || k == Keys.PageDown || k == Keys.Tab;
        }

        private static void RepeatTick()
        {
            if (repeatKey == Keys.None) return;
            if (!wm.Keyboard.KeyboardState.IsKeyDown(repeatKey)) { repeatKey = Keys.None; return; }
            if (Environment.TickCount < repeatAt) return;
            repeatAt = Environment.TickCount + 70;
            HandleKey(repeatKey);
        }

        private static bool HandleKey(Keys key)
        {
            if (Alt) return false;

            // Keys that work everywhere.
            if (key == Keys.F11 && Ctrl) { DumpTree(); return true; }
            if (key == Keys.F5 && !Ctrl) { ReadScreen(); return true; }
            if (key == Keys.F6) { WhereAmI(); return true; }
            if (key == Keys.F8) { ReadChat = !ReadChat; Speech.Say(ReadChat ? "chat reading on" : "chat reading off"); return true; }
            if (key == Keys.F9) { ReadTip(); return true; }
            if (key == Keys.F7) { ReadLastChat(); return true; }

            if (menu != null) return MenuKey(key);

            if (scope == null) return false;
            Rebuild();
            if (focus == null || !items.Contains(focus)) focus = items.FirstOrDefault();
            if (focus == null) return false;
            Kind k = Describe.KindOf(focus);

            if (key == Keys.Tab)
            {
                if (Ctrl) return SwitchTabs(Shift ? -1 : 1);
                Move(Shift ? -1 : 1);
                return true;
            }

            if (k == Kind.TextBox) return TextBoxKey(key);

            switch (key)
            {
                case Keys.Up:
                case Keys.Down:
                    {
                        int dir = key == Keys.Down ? 1 : -1;
                        if (k == Kind.DropDown) { StepDrop((XNADropDown)focus, dir); return true; }
                        if (k == Kind.List) { StepList((XNAListBox)focus, dir); return true; }
                        if (k == Kind.MultiList) { StepMulti((XNAMultiColumnListBox)focus, dir); return true; }
                        Move(dir);
                        return true;
                    }
                case Keys.Left:
                case Keys.Right:
                    {
                        int dir = key == Keys.Right ? 1 : -1;
                        if (k == Kind.DropDown) { StepDrop((XNADropDown)focus, dir); return true; }
                        if (k == Kind.Trackbar) { StepTrack((XNATrackbar)focus, dir); return true; }
                        if (k == Kind.Tabs) { StepTabs((XNATabControl)focus, dir); return true; }
                        return true;
                    }
                case Keys.PageUp:
                case Keys.PageDown:
                    {
                        int dir = key == Keys.PageDown ? 10 : -10;
                        if (k == Kind.List) { StepList((XNAListBox)focus, dir); return true; }
                        if (k == Kind.MultiList) { StepMulti((XNAMultiColumnListBox)focus, dir); return true; }
                        if (k == Kind.DropDown) { StepDrop((XNADropDown)focus, dir); return true; }
                        if (k == Kind.Trackbar) { StepTrack((XNATrackbar)focus, dir); return true; }
                        return true;
                    }
                case Keys.Home:
                case Keys.End:
                    {
                        bool end = key == Keys.End;
                        if (k == Kind.List) { StepList((XNAListBox)focus, end ? 100000 : -100000); return true; }
                        if (k == Kind.MultiList) { StepMulti((XNAMultiColumnListBox)focus, end ? 100000 : -100000); return true; }
                        if (k == Kind.DropDown) { StepDrop((XNADropDown)focus, end ? 100000 : -100000); return true; }
                        if (k == Kind.Trackbar) { StepTrack((XNATrackbar)focus, end ? 100000 : -100000); return true; }
                        focus = end ? items.Last() : items.First();
                        SayFocus(true);
                        return true;
                    }
                case Keys.Enter:
                    Activate(focus, true);
                    return true;
                case Keys.Space:
                    Activate(focus, false);
                    return true;
                case Keys.Escape:
                    return Back();
                case Keys.Apps:
                    RightClick(focus);
                    return true;
                case Keys.F10:
                    if (Shift) { RightClick(focus); return true; }
                    return false;
            }

            if (!Ctrl && ((key >= Keys.A && key <= Keys.Z) || (key >= Keys.D0 && key <= Keys.D9)))
            {
                char ch = key >= Keys.A && key <= Keys.Z ? (char)('a' + (key - Keys.A)) : (char)('0' + (key - Keys.D0));
                return Letter(k, ch);
            }
            return false;
        }

        private static bool TextBoxKey(Keys key)
        {
            var tb = (XNATextBox)focus;
            switch (key)
            {
                case Keys.Up:
                case Keys.Down:
                    Speech.Say(Describe.Value(tb));
                    return true;
                case Keys.Escape:
                    return Back();
            }
            return false;
        }

        private static void Move(int dir)
        {
            if (items.Count == 0) return;
            int i = items.IndexOf(focus);
            if (i < 0) i = dir > 0 ? -1 : items.Count;
            i += dir;
            if (i >= items.Count) i = 0;
            if (i < 0) i = items.Count - 1;
            focus = items[i];
            SayFocus(true);
        }

        private static void SayFocus(bool interrupt)
        {
            if (focus == null) return;
            ClearTextSelectionIfNeeded();
            if (focus is XNATextBox tb) { echoBox = tb; echoText = tb.Text ?? ""; echoPos = tb.InputPosition; }
            Speech.Say(Describe.Line(focus, labels), interrupt);
        }

        private static bool Letter(Kind k, char ch)
        {
            if (k == Kind.DropDown)
            {
                var dd = (XNADropDown)focus;
                for (int step = 1; step <= dd.Items.Count; step++)
                {
                    int i = (dd.SelectedIndex + step) % dd.Items.Count;
                    if (dd.Items[i].Selectable && Describe.DropItemText(dd, i).ToLowerInvariant().StartsWith(ch.ToString()))
                    {
                        SetDrop(dd, i);
                        return true;
                    }
                }
                return true;
            }
            if (k == Kind.List)
            {
                var lb = (XNAListBox)focus;
                int n = lb.Items.Count;
                for (int step = 1; step <= n; step++)
                {
                    int i = ((lb.SelectedIndex < 0 ? -1 : lb.SelectedIndex) + step) % n;
                    if (lb.Items[i].Selectable && lb.Items[i].Visible && Describe.ListItemText(lb, i).ToLowerInvariant().StartsWith(ch.ToString()))
                    {
                        SetList(lb, i);
                        return true;
                    }
                }
                return true;
            }
            if (k == Kind.MultiList)
            {
                var ml = (XNAMultiColumnListBox)focus;
                int n = ml.ItemCount;
                for (int step = 1; step <= n; step++)
                {
                    int i = ((ml.SelectedIndex < 0 ? -1 : ml.SelectedIndex) + step) % n;
                    if (Describe.RowText(ml, i).ToLowerInvariant().StartsWith(ch.ToString()))
                    {
                        SetMulti(ml, i);
                        return true;
                    }
                }
                return true;
            }
            // Jump to the next control whose name starts with the letter.
            int start = items.IndexOf(focus);
            for (int step = 1; step <= items.Count; step++)
            {
                var c = items[(start + step) % items.Count];
                if (Describe.NameOf(c, labels).ToLowerInvariant().StartsWith(ch.ToString()))
                {
                    focus = c;
                    SayFocus(true);
                    return true;
                }
            }
            return true;
        }

        // ---------------------------------------------------------------- control actions

        private static void StepDrop(XNADropDown dd, int dir)
        {
            if (!dd.AllowDropDown) { Speech.Say(Describe.Value(dd) + ", unavailable"); return; }
            int n = dd.Items.Count;
            if (n == 0) { Speech.Say("empty"); return; }
            int i = dd.SelectedIndex;
            int target = i;
            int moves = Math.Abs(dir);
            int sign = Math.Sign(dir);
            int cur = i;
            for (int m = 0; m < moves; m++)
            {
                int next = cur + sign;
                while (next >= 0 && next < n && !dd.Items[next].Selectable) next += sign;
                if (next < 0 || next >= n) break;
                cur = next;
            }
            target = cur;
            if (target == i) { Speech.Say(Describe.Value(dd)); return; }
            SetDrop(dd, target);
        }

        private static void SetDrop(XNADropDown dd, int i)
        {
            dd.SelectedIndex = i;
            Speech.Say(Describe.DropItemText(dd, dd.SelectedIndex));
        }

        private static void StepList(XNAListBox lb, int dir)
        {
            int n = lb.Items.Count;
            if (n == 0) { Speech.Say("empty"); return; }
            int cur = lb.SelectedIndex;
            if (cur < 0 || cur >= n) cur = dir > 0 ? -1 : n;
            int sign = Math.Sign(dir);
            int moves = Math.Abs(dir);
            int best = -1;
            int pos = cur;
            string heading = "";
            for (int m = 0; m < moves; m++)
            {
                int next = pos + sign;
                while (next >= 0 && next < n && (!lb.Items[next].Visible || !lb.Items[next].Selectable))
                {
                    // Section headings (not selectable) are announced as they are passed.
                    if (lb.Items[next].Visible && !string.IsNullOrWhiteSpace(lb.Items[next].Text)) heading = Describe.Clean(lb.Items[next].Text);
                    next += sign;
                }
                if (next < 0 || next >= n) break;
                pos = next;
                best = pos;
            }
            if (best < 0)
            {
                Speech.Say(lb.SelectedIndex >= 0 ? Describe.ListItemText(lb, lb.SelectedIndex) : "empty");
                return;
            }
            if (sign < 0) heading = HeadingAbove(lb, best) == HeadingAbove(lb, lb.SelectedIndex) ? "" : HeadingAbove(lb, best);
            SetList(lb, best, heading);
        }

        /// <summary>Text of the nearest unselectable heading item above index i.</summary>
        private static string HeadingAbove(XNAListBox lb, int i)
        {
            for (int j = Math.Min(i, lb.Items.Count - 1); j >= 0; j--)
            {
                var it = lb.Items[j];
                if (it.Visible && !it.Selectable && !string.IsNullOrWhiteSpace(it.Text)) return Describe.Clean(it.Text);
            }
            return "";
        }

        private static void SetList(XNAListBox lb, int i, string heading = "")
        {
            lb.SelectedIndex = i;
            try { lb.ScrollToSelectedElement(); } catch { }
            string s = Describe.ListItemText(lb, i) + ", " + (i + 1) + " of " + lb.Items.Count;
            if (heading.Length > 0) s = heading + ". " + s;
            Speech.Say(s);
        }

        private static void StepMulti(XNAMultiColumnListBox ml, int dir)
        {
            int n = ml.ItemCount;
            if (n == 0) { Speech.Say("empty"); return; }
            int cur = ml.SelectedIndex;
            int target;
            if (cur < 0) target = dir > 0 ? 0 : n - 1;
            else target = Math.Max(0, Math.Min(n - 1, cur + dir));
            if (target == cur) { Speech.Say(Describe.RowText(ml, cur)); return; }
            SetMulti(ml, target);
        }

        private static void SetMulti(XNAMultiColumnListBox ml, int i)
        {
            ml.SelectedIndex = i;
            try
            {
                if (i < ml.TopIndex) ml.SetTopIndex(i);
                else if (i > ml.LastIndex) ml.SetTopIndex(Math.Max(0, i - (ml.LastIndex - ml.TopIndex)));
            }
            catch { }
            Speech.Say(Describe.RowText(ml, i) + ", " + (i + 1) + " of " + ml.ItemCount);
        }

        private static void StepTrack(XNATrackbar tr, int dir)
        {
            int range = tr.MaxValue - tr.MinValue;
            int step = Math.Abs(dir) >= 10 ? Math.Max(1, range / 10) : 1;
            if (Math.Abs(dir) >= 100000) step = range;
            tr.Value = tr.Value + Math.Sign(dir) * step;
            Speech.Say(Describe.TrackText(tr));
        }

        private static void StepTabs(XNATabControl tc, int dir)
        {
            int n = tc.Tabs.Count;
            if (n == 0) return;
            int i = tc.SelectedTabIndex;
            for (int step = 1; step <= n; step++)
            {
                int next = ((i + dir * step) % n + n) % n;
                if (tc.Tabs[next].Selectable)
                {
                    tc.SelectedTabIndex = next;
                    break;
                }
            }
            Speech.Say(Describe.Value(tc));
        }

        private static bool SwitchTabs(int dir)
        {
            var tc = items.OfType<XNATabControl>().FirstOrDefault();
            if (tc == null) return false;
            focus = tc;
            StepTabs(tc, dir);
            return true;
        }

        private static void Activate(XNAControl c, bool enter)
        {
            Kind k = Describe.KindOf(c);
            switch (k)
            {
                case Kind.Button:
                case Kind.Link:
                    {
                        if (!Describe.Available(c)) { Speech.Say("unavailable"); return; }
                        ResetDoubleClick(c);
                        c.OnLeftClick(new InputEventArgs());
                        if (c is XNAClientToggleButton || Describe.Value(c).Length > 0) Speech.Say(Describe.Value(c));
                        return;
                    }
                case Kind.CheckBox:
                    {
                        var cb = (XNACheckBox)c;
                        if (!cb.AllowChecking) { Speech.Say("unavailable"); return; }
                        ResetDoubleClick(c);
                        cb.OnLeftClick(new InputEventArgs());
                        Speech.Say(cb.Checked ? "checked" : "not checked");
                        return;
                    }
                case Kind.List:
                    {
                        var lb = (XNAListBox)c;
                        if (lb.SelectedIndex < 0) { Speech.Say("nothing selected"); return; }
                        if (enter)
                        {
                            selChangedField?.SetValue(lb, false);
                            if (!RaiseEvent(lb, typeof(XNAControl), "DoubleLeftClick", new InputEventArgs())) PressDefault();
                        }
                        else
                        {
                            RaiseEvent(lb, typeof(XNAControl), "LeftClick", new InputEventArgs());
                        }
                        return;
                    }
                case Kind.MultiList:
                    {
                        var ml = (XNAMultiColumnListBox)c;
                        if (ml.SelectedIndex < 0) { Speech.Say("nothing selected"); return; }
                        string evt = enter ? "DoubleLeftClick" : "LeftClick";
                        if (!RaiseEvent(ml, typeof(XNAControl), evt, new InputEventArgs()) && enter) PressDefault();
                        return;
                    }
                default:
                    Speech.Say(Describe.Line(c, labels));
                    return;
            }
        }

        private static void ResetDoubleClick(XNAControl c)
        {
            try { lastClickField?.SetValue(c, TimeSpan.FromSeconds(10)); } catch { }
        }

        private static void RightClick(XNAControl c)
        {
            var e = new InputEventArgs();
            if (c is XNAListBox || c is XNAMultiColumnListBox)
            {
                RaiseEvent(c, typeof(XNAControl), "RightClick", e);
            }
            else
            {
                c.OnRightClick(e);
            }
        }

        /// <summary>Invokes an event's handlers; false when it has none.</summary>
        public static bool RaiseEvent(object target, Type declaring, string name, object args)
        {
            FieldInfo f = declaring.GetField(name, All);
            var d = f?.GetValue(target) as Delegate;
            if (d == null) { Log.Write("no handlers for " + name + " on " + target.GetType().Name); return false; }
            d.DynamicInvoke(target, args);
            return true;
        }

        private static readonly string[] defaultWords = { "launch", "load", "play", "join", "start", "ok", "select", "accept", "confirm", "continue" };

        /// <summary>Enter on a list that has no double-click action presses the screen's main button.</summary>
        private static void PressDefault()
        {
            foreach (string w in defaultWords)
            {
                foreach (XNAControl c in items)
                {
                    if (!(c is XNAButton) || !Describe.Available(c)) continue;
                    string name = Describe.NameOf(c, labels).ToLowerInvariant();
                    if (name == w || name.StartsWith(w + " ") || name.EndsWith(" " + w))
                    {
                        Log.Write("enter presses " + c.Name);
                        Speech.Say(Describe.NameOf(c, labels));
                        ResetDoubleClick(c);
                        c.OnLeftClick(new InputEventArgs());
                        return;
                    }
                }
            }
        }

        private static readonly string[] backWords = { "cancel", "back", "return", "close", "leave", "main menu", "no" };

        /// <summary>Escape: press the screen's Cancel/Back/Close button, if it has one.</summary>
        private static bool Back()
        {
            foreach (string w in backWords)
            {
                foreach (XNAControl c in items)
                {
                    if (!(c is XNAButton) || !Describe.Available(c)) continue;
                    string name = Describe.NameOf(c, labels).ToLowerInvariant();
                    string id = (c.Name ?? "").ToLowerInvariant();
                    if (name == w || name.StartsWith(w + " ") || id.Contains(w.Replace(" ", "")))
                    {
                        if (id.Contains("exit") || id.Contains("quit")) continue;
                        Log.Write("escape presses " + c.Name);
                        Speech.Say(Describe.NameOf(c, labels));
                        ResetDoubleClick(c);
                        c.OnLeftClick(new InputEventArgs());
                        return true;
                    }
                }
            }
            return false;
        }

        // ---------------------------------------------------------------- reading

        private static void ReadScreen()
        {
            if (scope == null) { Speech.Say("nothing on screen"); return; }
            Rebuild();
            var sb = new StringBuilder(scopeName);
            foreach (XNALabel l in labels)
            {
                string t = Describe.Clean(l.Text);
                if (t.Length > 0) sb.Append(". ").Append(t);
            }
            foreach (XNAControl c in items)
            {
                if (Describe.KindOf(c) == Kind.Text) sb.Append(". ").Append(Describe.Clean(c.Text));
            }
            Speech.Say(sb.ToString());
        }

        private static void WhereAmI()
        {
            if (menu != null) { Speech.Say("menu, " + MenuItemText(menuIndex)); return; }
            if (scope == null) { Speech.Say("nothing on screen"); return; }
            Rebuild();
            int i = items.IndexOf(focus);
            string s = scopeName;
            if (focus != null) s += ". " + Describe.Line(focus, labels) + ". " + (i + 1) + " of " + items.Count;
            Speech.Say(s);
        }

        private static void ReadTip()
        {
            if (focus == null) return;
            string tip = Describe.ToolTipOf(focus);
            Speech.Say(tip.Length > 0 ? tip : "no description");
        }

        private static ChatListBox lastChatBox;

        private static void ReadLastChat()
        {
            if (lastChatBox == null || lastChatBox.Items.Count == 0) { Speech.Say("no chat"); return; }
            int n = lastChatBox.Items.Count;
            var sb = new StringBuilder();
            for (int i = Math.Max(0, n - 3); i < n; i++) sb.Append(Describe.Clean(lastChatBox.Items[i].Text)).Append(". ");
            Speech.Say(sb.ToString());
        }

        public static void OnChat(ChatListBox box, ChatMessage message)
        {
            if (!Describe.Shown(box)) return;
            if (scope == null || !(scope == box || scope.IsParentOf(box))) return;
            lastChatBox = box;
            if (!ReadChat) return;
            string text = message.SenderName == null ? message.Message : message.SenderName + ": " + message.Message;
            Speech.Say(Describe.Clean(text), false);
        }

        // ---------------------------------------------------------------- text box echo

        private static void EchoText()
        {
            var tb = focus as XNATextBox;
            if (tb == null || menu != null) { echoBox = null; return; }
            string t = tb.Text ?? "";
            int pos = tb.InputPosition;
            if (tb != echoBox) { echoBox = tb; echoText = t; echoPos = pos; return; }
            if (t == echoText && pos == echoPos) return;
            bool secret = tb is XNAPasswordBox;
            if (t != echoText)
            {
                if (t.Length == echoText.Length + 1 && pos > 0 && pos <= t.Length)
                {
                    char c = t[pos - 1];
                    Speech.Say(secret ? "star" : CharName(c));
                }
                else if (t.Length == echoText.Length - 1)
                {
                    int i = 0;
                    while (i < t.Length && t[i] == echoText[i]) i++;
                    char c = echoText[Math.Min(i, echoText.Length - 1)];
                    Speech.Say(secret ? "star" : CharName(c));
                }
                else if (t.Length == 0)
                {
                    // cleared, for example after a chat line was sent
                }
            }
            else
            {
                if (pos >= t.Length) Speech.Say("blank");
                else Speech.Say(secret ? "star" : CharName(t[pos]));
            }
            echoText = t;
            echoPos = pos;
        }

        private static string CharName(char c)
        {
            switch (c)
            {
                case ' ': return "space";
                case '.': return "dot";
                case ',': return "comma";
                case '-': return "dash";
                case '_': return "underline";
                case '!': return "bang";
                case '?': return "question";
                case '@': return "at";
                case '#': return "number";
                case '/': return "slash";
                case '\\': return "backslash";
                case ':': return "colon";
                case ';': return "semicolon";
                case '\'': return "tick";
                case '"': return "quote";
            }
            if (char.IsUpper(c)) return "cap " + c;
            return c.ToString();
        }

        // ---------------------------------------------------------------- dev pad and dump

        /// <summary>
        /// Reads RA2Access_cmd.txt in the Resources folder: one command per line, run one at a time.
        /// "key Down", "key Shift+Tab", "type hello", "dump", "focus btnName".
        /// </summary>
        private static void DevPadTick()
        {
            if (frame % 15 == 0)
            {
                string path = Path.Combine(Log.Dir, "RA2Access_cmd.txt");
                try
                {
                    if (File.Exists(path))
                    {
                        string[] lines = File.ReadAllLines(path);
                        File.Delete(path);
                        foreach (string l in lines)
                        {
                            if (l.Trim().Length > 0) commands.Enqueue(l.Trim());
                        }
                    }
                }
                catch { }
            }
            if (commandGap > 0) { commandGap--; return; }
            if (commands.Count == 0) return;
            string cmd = commands.Dequeue();
            commandGap = 12;
            Log.Write("CMD " + cmd);
            try { RunCommand(cmd); }
            catch (Exception e) { Log.Write("ERROR cmd: " + e); }
        }

        private static void RunCommand(string cmd)
        {
            int sp = cmd.IndexOf(' ');
            string verb = sp < 0 ? cmd : cmd.Substring(0, sp);
            string arg = sp < 0 ? "" : cmd.Substring(sp + 1);
            switch (verb.ToLowerInvariant())
            {
                case "key":
                    {
                        injShift = injCtrl = false;
                        Keys key = Keys.None;
                        foreach (string part in arg.Split('+'))
                        {
                            if (part.Equals("shift", StringComparison.OrdinalIgnoreCase)) injShift = true;
                            else if (part.Equals("ctrl", StringComparison.OrdinalIgnoreCase)) injCtrl = true;
                            else key = (Keys)Enum.Parse(typeof(Keys), part, true);
                        }
                        bool used = HandleKey(key);
                        injShift = injCtrl = false;
                        if (!used)
                        {
                            passThrough = true;
                            try { doKeyDown.Invoke(wm.Keyboard, new object[] { key }); }
                            finally { passThrough = false; }
                        }
                        break;
                    }
                case "type":
                    if (focus is XNATextBox tb)
                    {
                        tb.Text = (tb.Text ?? "") + arg;
                        tb.InputPosition = tb.Text.Length;
                    }
                    break;
                case "dump":
                    DumpTree();
                    break;
                case "focus":
                    Rebuild();
                    var c = items.FirstOrDefault(x => x.Name == arg);
                    if (c != null) { focus = c; SayFocus(true); }
                    else Log.Write("no item " + arg);
                    break;
            }
        }

        private static void DumpTree()
        {
            var sb = new StringBuilder();
            sb.AppendLine("TREE scope=" + (scope == null ? "none" : scope.Name) + " focused=" + wm.FocusedControl?.Name + " selected=" + wm.SelectedControl?.Name);
            foreach (XNAControl r in RootControls()) Describe.Dump(r, 0, sb);
            Rebuild();
            sb.AppendLine("ITEMS:");
            foreach (XNAControl c in items) sb.AppendLine("  " + c.Name + " = " + Describe.Line(c, labels));
            Log.Write(sb.ToString());
            Speech.Say("dumped");
        }
    }
}
