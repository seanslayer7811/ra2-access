using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Text.RegularExpressions;
using ClientGUI;
using Microsoft.Xna.Framework;
using Rampastring.XNAUI.XNAControls;

namespace RA2Access
{
    internal enum Kind { None, Button, CheckBox, DropDown, List, MultiList, TextBox, Trackbar, Tabs, Link, Text }

    /// <summary>Turns client controls into spoken names, roles and values.</summary>
    internal static class Describe
    {
        private const BindingFlags All = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;

        public static Kind KindOf(XNAControl c)
        {
            if (c == null) return Kind.None;
            if (c is XNAContextMenu || c is ToolTip || c is XNAScrollBar || c is XNAHorizontalScrollBar) return Kind.None;
            if (c is XNAMultiColumnListBox) return Kind.MultiList;
            if (c is XNAListBox) return c.Parent is XNAMultiColumnListBox ? Kind.None : Kind.List;
            if (c is XNADropDown) return Kind.DropDown;
            if (c is XNATextBox) return Kind.TextBox;
            if (c is XNACheckBox) return Kind.CheckBox;
            if (c is XNATrackbar) return Kind.Trackbar;
            if (c is XNATabControl) return Kind.Tabs;
            if (c is XNAButton) return Kind.Button;
            if (c is XNALinkLabel) return Kind.Link;
            // Briefings and descriptions: readable with Tab when they hold text.
            if (c is XNATextBlock && !string.IsNullOrWhiteSpace(c.Text)) return Kind.Text;
            return Kind.None;
        }

        /// <summary>Turns a control name like "btnLaunchGame" into "Launch Game".</summary>
        public static string Pretty(string name)
        {
            if (string.IsNullOrEmpty(name)) return "";
            name = Regex.Replace(name, "^(btn|dd|lbl|chkb|chk|cmb|lbx|lb|lst|tbx|tb|cb|pnl|panel|tab|trb|tbar|mclb|rb|ddl|cmbx)(?=[A-Z0-9])", "");
            name = Regex.Replace(name, "([a-z])([A-Z])", "$1 $2");
            name = Regex.Replace(name, "([A-Za-z])([0-9])", "$1 $2");
            name = name.Replace('_', ' ').Trim();
            return name;
        }

        public static string Clean(string s)
        {
            if (s == null) return "";
            s = s.Replace("\r", " ").Replace("\n", " ").Replace("@", " ");
            s = Regex.Replace(s, "\\s+", " ").Trim();
            return s;
        }

        public static Rectangle Rect(XNAControl c)
        {
            try { return c.GetWindowRectangle(); }
            catch { return Rectangle.Empty; }
        }

        /// <summary>True when the control and all its parents are shown and enabled.</summary>
        public static bool Shown(XNAControl c)
        {
            for (XNAControl p = c; p != null; p = p.Parent)
            {
                if (!p.Visible || !p.Enabled) return false;
            }
            return true;
        }

        public static string ToolTipOf(XNAControl c)
        {
            if (c == null) return "";
            try
            {
                if (c is IToolTipContainer tc && tc.ToolTip != null) return Clean(tc.ToolTip.Text);
                for (Type t = c.GetType(); t != null && t != typeof(object); t = t.BaseType)
                {
                    foreach (FieldInfo f in t.GetFields(All | BindingFlags.DeclaredOnly))
                    {
                        if (typeof(ToolTip).IsAssignableFrom(f.FieldType))
                        {
                            var tt = f.GetValue(c) as ToolTip;
                            if (tt != null) return Clean(tt.Text);
                        }
                    }
                }
            }
            catch { }
            return "";
        }

        /// <summary>Visible labels of the screen, used to name the controls next to them.</summary>
        public static List<XNALabel> Labels(XNAControl root)
        {
            var list = new List<XNALabel>();
            AddLabels(root, list);
            return list;
        }

        private static void AddLabels(XNAControl c, List<XNALabel> list)
        {
            if (!c.Visible || !c.Enabled) return;
            if (c is XNALabel l)
            {
                if (!string.IsNullOrWhiteSpace(l.Text)) list.Add(l);
            }
            if (KindOf(c) != Kind.None && !(c is XNATrackbar)) return;
            foreach (XNAControl ch in c.Children) AddLabels(ch, list);
        }

        /// <summary>The label written to the left of a control, or just above it.</summary>
        public static string NearLabel(XNAControl c, List<XNALabel> labels)
        {
            Rectangle r = Rect(c);
            XNALabel best = null;
            int bestGap = int.MaxValue;
            foreach (XNALabel l in labels)
            {
                if (l.IsParentOf(c) || c.IsParentOf(l)) continue;
                Rectangle lr = Rect(l);
                bool vOverlap = lr.Top < r.Bottom && lr.Bottom > r.Top;
                if (vOverlap && lr.Right <= r.Left + 6 && r.Left - lr.Right <= 220)
                {
                    int gap = r.Left - lr.Right;
                    if (gap < bestGap) { bestGap = gap; best = l; }
                }
            }
            if (best != null) return Clean(best.Text).TrimEnd(':').Trim();
            bestGap = int.MaxValue;
            foreach (XNAControl l in labels)
            {
                if (l.IsParentOf(c) || c.IsParentOf(l)) continue;
                Rectangle lr = Rect(l);
                bool hOverlap = lr.Left < r.Right && lr.Right > r.Left;
                if (hOverlap && lr.Bottom <= r.Top + 4 && r.Top - lr.Bottom <= 30)
                {
                    int gap = r.Top - lr.Bottom;
                    if (gap < bestGap) { bestGap = gap; best = (XNALabel)l; }
                }
            }
            if (best != null) return Clean(best.Text).TrimEnd(':').Trim();
            return "";
        }

        private static readonly Regex playerSlot = new Regex("^ddPlayer(Name|Side|Color|Start|Team)(\\d+)$");

        public static string NameOf(XNAControl c, List<XNALabel> labels)
        {
            Kind k = KindOf(c);
            string text = "";
            var m = playerSlot.Match(c.Name ?? "");
            if (m.Success)
            {
                string slot = "Player " + (int.Parse(m.Groups[2].Value) + 1);
                return m.Groups[1].Value == "Name" ? slot : slot + " " + m.Groups[1].Value.ToLowerInvariant();
            }
            if (k == Kind.Button || k == Kind.CheckBox || k == Kind.Link) text = Clean(c.Text);
            if (text.Length == 0 && k != Kind.Button && k != Kind.CheckBox) text = NearLabel(c, labels);
            if (text.Length == 0)
            {
                string tip = ToolTipOf(c);
                if (tip.Length > 0 && tip.Length <= 60) text = tip;
            }
            if (text.Length == 0) text = Pretty(c.Name);
            return text;
        }

        public static string Role(Kind k)
        {
            switch (k)
            {
                case Kind.Button: return "button";
                case Kind.CheckBox: return "check box";
                case Kind.DropDown: return "combo box";
                case Kind.List: return "list";
                case Kind.MultiList: return "list";
                case Kind.TextBox: return "edit";
                case Kind.Trackbar: return "slider";
                case Kind.Tabs: return "tabs";
                case Kind.Link: return "link";
                case Kind.Text: return "text";
            }
            return "";
        }

        public static bool Available(XNAControl c)
        {
            switch (c)
            {
                case XNAButton b: return b.AllowClick;
                case XNACheckBox cb: return cb.AllowChecking;
                case XNADropDown dd: return dd.AllowDropDown;
            }
            return true;
        }

        /// <summary>Current value: check state, selected item and so on.</summary>
        public static string Value(XNAControl c)
        {
            switch (c)
            {
                case XNAClientToggleButton tb:
                    return tb.Checked ? "on" : "off";
                case XNAButton b:
                    {
                        Type t = b.GetType();
                        if (t.IsGenericType && t.Name.StartsWith("XNAClientStateButton"))
                        {
                            object st = t.GetMethod("GetState")?.Invoke(b, null);
                            return st == null ? "" : Pretty(st.ToString());
                        }
                        return "";
                    }
                case XNACheckBox cb:
                    return cb.Checked ? "checked" : "not checked";
                case XNADropDown dd:
                    return dd.SelectedIndex < 0 || dd.SelectedItem == null ? "none" : DropItemText(dd, dd.SelectedIndex);
                case XNAMultiColumnListBox ml:
                    if (ml.ItemCount == 0) return "empty";
                    if (ml.SelectedIndex < 0) return ml.ItemCount + " items";
                    return RowText(ml, ml.SelectedIndex) + ", " + (ml.SelectedIndex + 1) + " of " + ml.ItemCount;
                case XNAListBox lb:
                    {
                        int n = lb.Items.Count;
                        if (n == 0) return "empty";
                        if (lb.SelectedIndex < 0 || lb.SelectedIndex >= n) return n + " items";
                        return ListItemText(lb, lb.SelectedIndex) + ", " + (lb.SelectedIndex + 1) + " of " + n;
                    }
                case XNAPasswordBox pb:
                    return string.IsNullOrEmpty(pb.Text) ? "blank" : pb.Text.Length + " characters";
                case XNATextBox tx:
                    return string.IsNullOrEmpty(tx.Text) ? "blank" : Clean(tx.Text);
                case XNATrackbar tr:
                    return TrackText(tr);
                case XNATabControl tc:
                    if (tc.SelectedTabIndex < 0 || tc.SelectedTabIndex >= tc.Tabs.Count) return "";
                    return Clean(tc.Tabs[tc.SelectedTabIndex].Text) + ", " + (tc.SelectedTabIndex + 1) + " of " + tc.Tabs.Count;
            }
            return "";
        }

        /// <summary>
        /// Slider value; when one label sits under each step (Easy, Normal, Hard) that label is used.
        /// </summary>
        public static string TrackText(XNATrackbar tr)
        {
            int steps = tr.MaxValue - tr.MinValue + 1;
            if (steps >= 2 && steps <= 10 && tr.Parent != null)
            {
                Rectangle r = Rect(tr);
                var under = new List<XNALabel>();
                foreach (XNAControl ch in tr.Parent.Children)
                {
                    if (!(ch is XNALabel l) || !l.Visible || string.IsNullOrWhiteSpace(l.Text)) continue;
                    Rectangle lr = Rect(l);
                    if (lr.Top >= r.Bottom - 2 && lr.Top - r.Bottom <= 30 && lr.Left >= r.Left - 20 && lr.Left <= r.Right + 20) under.Add(l);
                }
                if (under.Count == steps)
                {
                    under.Sort((a, b) => Rect(a).Left.CompareTo(Rect(b).Left));
                    return Clean(under[tr.Value - tr.MinValue].Text);
                }
            }
            return tr.Value.ToString();
        }

        public static string DropItemText(XNADropDown dd, int i)
        {
            if (i < 0 || i >= dd.Items.Count) return "";
            string t = Clean(dd.Items[i].Text);
            if (t.Length == 0) t = "none";
            else if (t == "???") t = "random";
            else if (t == "-") t = "none";
            return t;
        }

        public static string ListItemText(XNAListBox lb, int i)
        {
            if (i < 0 || i >= lb.Items.Count) return "";
            var item = lb.Items[i];
            string t = Clean(item.Text);
            if (t.Length == 0 && item.Tag != null) t = Clean(Custom.TagText(item.Tag));
            if (t.Length == 0) t = "blank";
            if (item.IsHeader) t += ", heading";
            return t;
        }

        private static readonly FieldInfo listBoxesField = typeof(XNAMultiColumnListBox).GetField("listBoxes", All);
        private static readonly FieldInfo headersField = typeof(XNAMultiColumnListBox).GetField("headers", All);

        public static int ColumnCount(XNAMultiColumnListBox ml)
        {
            var lbs = listBoxesField?.GetValue(ml) as List<XNAListBox>;
            return lbs == null ? 0 : lbs.Count;
        }

        public static string HeaderText(XNAMultiColumnListBox ml, int col)
        {
            var hs = headersField?.GetValue(ml) as List<XNAPanel>;
            if (hs == null || col >= hs.Count) return "";
            XNAPanel h = hs[col];
            if (!string.IsNullOrWhiteSpace(h.Text)) return Clean(h.Text);
            foreach (XNAControl ch in h.Children)
            {
                if (ch is XNALabel l && !string.IsNullOrWhiteSpace(l.Text)) return Clean(l.Text);
            }
            return "";
        }

        public static string RowText(XNAMultiColumnListBox ml, int row)
        {
            var parts = new List<string>();
            int cols = ColumnCount(ml);
            for (int i = 0; i < cols; i++)
            {
                XNAListBoxItem it;
                try { it = ml.GetItem(i, row); } catch { continue; }
                if (it == null) continue;
                string t = Clean(it.Text);
                if (t.Length == 0 && it.Tag != null) t = Clean(Custom.TagText(it.Tag));
                if (t.Length == 0) continue;
                if (parts.Count > 0)
                {
                    string h = HeaderText(ml, i);
                    if (h.Length > 0) t = h + " " + t;
                }
                parts.Add(t);
            }
            return parts.Count == 0 ? "blank" : string.Join(", ", parts);
        }

        /// <summary>Full spoken line for a focused control: name, role, value, availability.</summary>
        public static string Line(XNAControl c, List<XNALabel> labels)
        {
            Kind k = KindOf(c);
            if (k == Kind.Text) return Clean(c.Text);
            if (k == Kind.Tabs)
            {
                var tc = (XNATabControl)c;
                if (tc.SelectedTabIndex < 0 || tc.SelectedTabIndex >= tc.Tabs.Count) return "tabs";
                return Clean(tc.Tabs[tc.SelectedTabIndex].Text) + " tab, " + (tc.SelectedTabIndex + 1) + " of " + tc.Tabs.Count;
            }
            var sb = new StringBuilder();
            string name = NameOf(c, labels);
            sb.Append(name);
            string role = Role(k);
            if (k == Kind.TextBox && c is XNAPasswordBox) role = "password edit";
            if (role.Length > 0) sb.Append(", ").Append(role);
            string v = Value(c);
            if (v.Length > 0 && v != name) sb.Append(", ").Append(v);
            if (!Available(c)) sb.Append(", unavailable");
            return sb.ToString();
        }

        /// <summary>One line per control for the log.</summary>
        public static void Dump(XNAControl c, int depth, StringBuilder sb)
        {
            Rectangle r = Rect(c);
            sb.Append(' ', depth * 2)
              .Append(c.GetType().Name).Append(" '").Append(c.Name).Append("'")
              .Append(" text='").Append(Clean(c.Text).Length > 80 ? Clean(c.Text).Substring(0, 80) : Clean(c.Text)).Append("'")
              .Append(c.Visible ? "" : " HIDDEN").Append(c.Enabled ? "" : " DISABLED")
              .Append(" [").Append(r.X).Append(',').Append(r.Y).Append(' ').Append(r.Width).Append('x').Append(r.Height).Append(']');
            Kind k = KindOf(c);
            if (k != Kind.None) sb.Append(" <").Append(k).Append(": ").Append(Value(c)).Append(">");
            string tip = ToolTipOf(c);
            if (tip.Length > 0) sb.Append(" tip='").Append(tip.Length > 80 ? tip.Substring(0, 80) : tip).Append("'");
            sb.AppendLine();
            foreach (XNAControl ch in c.Children) Dump(ch, depth + 1, sb);
        }
    }
}
