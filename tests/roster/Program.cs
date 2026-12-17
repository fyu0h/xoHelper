using System.Text.Json.Nodes;
using WeChat_PC_x_GUI;

static JsonObject Row(string id, string name, bool saved = false, bool? placeholder = false)
{
    var row = new JsonObject { ["wxid"] = id, ["display_name"] = name, ["is_secret"] = saved };
    if (placeholder.HasValue) row["is_placeholder"] = placeholder.Value;
    return row;
}

static void Check(bool pass, string description)
{
    if (!pass) throw new InvalidOperationException(description);
    Console.WriteLine($"PASS {description}");
}

static SessionItemModel Find(SessionRoster roster, string id) => roster.Rows.Single(x => x.Wxid == id);

var roster = new SessionRoster();
roster.Merge(new JsonArray(Row("one", "one", true, true), Row("two", "two", true, null)), false);
Check(roster.RealCount == 0 && roster.Selected == 2 && !roster.Dirty,
    "explicit and legacy placeholders are saved selections, not real sessions");
roster.Merge(new JsonArray(Row("one", "  夏天  ", true), Row("two", "two", true, true),
    Row("three", "three", false, null)), true);
Check(roster.RealCount == 2 && roster.Rows.Count == 3 && roster.Selected == 2 &&
    Find(roster, "one").Caption == "夏天" && !Find(roster, "three").HasName,
    "ready snapshot replaces placeholders and distinguishes ID-only real sessions");
roster.Merge(new JsonArray(Row("one", "one", true), Row("two", "花园", true), Row("three", "🌿青禾")), true);
Check(Find(roster, "one").DisplayName == "夏天" && Find(roster, "three").Avatar == "🌿",
    "transient missing names keep the last name and emoji initials remain whole");

var notifications = 0;
roster.SelectionChanged += () => ++notifications;
var old = Find(roster, "one");
old.IsSecret = false;
old.IsSecret = false;
Find(roster, "three").IsSecret = true;
Check(roster.Dirty && roster.Selected == 2 && notifications == 2, "selection and removal raise one event each");
roster.Merge(new JsonArray(Row("one", "秋天", true), Row("two", "花园"), Row("three", "青禾")), true);
Check(!Find(roster, "one").IsSecret && Find(roster, "one").Caption == "秋天" &&
    !Find(roster, "two").IsSecret && Find(roster, "three").IsSecret && roster.Dirty,
    "pending edits survive refresh while clean rows follow the saved list");
old.IsSecret = true;
Check(notifications == 2, "discarded rows no longer notify the roster");
roster.Merge(new JsonArray(), false);
Check(roster.Rows.Count == 2 && roster.RealCount == 0 && roster.Selected == 1 &&
    Find(roster, "one").Changed && Find(roster, "three").Changed,
    "empty refresh retains both pending additions and removals");
roster.Merge(new JsonArray(Row("one", "秋天"), Row("three", "青禾", true)), true);
Check(!roster.Dirty && roster.Selected == 1, "matching save acknowledgement clears pending changes");
roster.Clear();
roster.Merge(new JsonArray(Row("one", "one")), true);
Check(!Find(roster, "one").HasName && roster.Selected == 0 && !roster.Dirty,
    "switching sources clears names and selections");

roster.Merge(new JsonArray(Row("a", "同名"), Row("b", "同名"), Row("cc", "唯一备注")), true);
Check(roster.Add("   ") != "" && roster.Add("同名") != "" && !roster.Dirty && roster.Rows.Count == 3,
    "empty or ambiguous manual additions have no side effects");
Check(roster.Add("  唯一备注  ") == "" && roster.Add("  B ") == "" && roster.Add("b") == "" &&
    roster.Selected == 2 && roster.Rows.Count == 3 && Find(roster, "b").IsSecret && Find(roster, "cc").IsSecret,
    "manual exact name and case-insensitive ID additions are idempotent");
Check(roster.Add("missing") == "" && Find(roster, "missing").Placeholder &&
    roster.RealCount == 3 && roster.Rows.Count == 4, "new manual ID is pending and not counted as a real session");
roster.Merge(new JsonArray(Row("missing", "新昵称")), true);
Check(!Find(roster, "missing").Placeholder && Find(roster, "missing").Changed &&
    Find(roster, "missing").Caption == "新昵称", "pending manual ID resolves without losing the edit");

roster.Clear();
roster.Merge(new JsonArray(Row("public@chatroom", "项目一"), Row("a", "Amy"),
    Row("team@chatroom", "项目二", true), Row("b", "Bobby", true)), true);
Check(roster.Filter("", true, false).Select(x => x.Wxid).SequenceEqual(new[] { "team@chatroom", "b", "a" }),
    "private filter keeps selected groups pinned");
Check(roster.Filter(" 项目 ", false, true).Single().Wxid == "team@chatroom" &&
    roster.Filter("CHATROOM", false, false).Count == 2 && roster.Filter("amy", true, false).Single().Wxid == "a",
    "search and selected-only filter compose for names, IDs and groups");

roster.Clear();
roster.Merge(new JsonArray(null, new JsonObject(), Row(" ", "无效"), Row("a", "a", true, true),
    Row("a", "已匹配", true), Row("a", "a", true, true)), true);
Check(roster.Rows.Count == 1 && roster.RealCount == 1 && roster.Selected == 1 &&
    Find(roster, "a").Caption == "已匹配", "ignore empty IDs and prefer real rows over duplicate placeholders");
roster.Merge(new JsonArray(Row("x", "x"), Row("x", "完整昵称")), true);
Check(roster.RealCount == 1 && Find(roster, "x").Caption == "完整昵称",
    "duplicate real ID retains an available nickname");
roster.Merge(new JsonArray(Row("x", "", true), Row("x", "更新昵称")), true);
Check(Find(roster, "x").Caption == "更新昵称" && roster.Selected == 1 && !roster.Dirty,
    "fresh duplicate nickname beats the cached name and a saved selection survives");

roster.Clear();
roster.Merge(new JsonArray(Row("saved", "", true, true), Row("a", "甲"), Row("b", "乙", true)), true);
Find(roster, "saved").IsSecret = false;
Find(roster, "a").IsSecret = true;
Find(roster, "b").IsSecret = false;
var submitted = roster.Rows.Where(x => x.IsSecret).Select(x => x.Wxid).ToList();
Find(roster, "a").IsSecret = false;
Find(roster, "b").IsSecret = true;
roster.Add("pending");
roster.AcceptSaved(submitted);
Check(roster.Rows.All(x => x.Wxid != "saved") && roster.RealCount == 2,
    "acknowledging an unchecked placeholder removes it without losing real sessions");
Check(Find(roster, "a").Saved && !Find(roster, "a").IsSecret && !Find(roster, "b").Saved &&
    Find(roster, "b").IsSecret && Find(roster, "pending").Changed && roster.Selected == 2 && roster.Dirty,
    "edits and manual additions during save remain pending");
roster.Merge(new JsonArray(Row("a", "甲", true), Row("b", "乙")), true);
Check(roster.Rows.Count == 3 && roster.Rows.All(x => x.Changed),
    "edits made during save survive the next server refresh");
roster.AcceptSaved(new[] { "b", "pending" });
Check(!roster.Dirty && roster.Selected == 2 && Find(roster, "pending").Placeholder,
    "acknowledging the latest edits resets all baselines");
roster.Merge(new JsonArray(), false);
roster.AcceptSaved(new[] { "b", "pending", "pending" });
Check(roster.RealCount == 0 && roster.Rows.Count == 2 && roster.Selected == 2 && !roster.Dirty,
    "acknowledged IDs missing from a concurrent refresh stay as saved placeholders");
