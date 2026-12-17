using System.ComponentModel;
using System.Globalization;
using System.Text.Json.Nodes;

namespace WeChat_PC_x_GUI;

public sealed class SessionItemModel : INotifyPropertyChanged
{
    public required string Wxid { get; init; }
    public required string DisplayName { get; init; }
    public bool Placeholder { get; init; }
    public bool Saved { get; init; }
    public bool IsGroup => Wxid.EndsWith("@chatroom", StringComparison.OrdinalIgnoreCase);
    public bool HasName => !string.IsNullOrWhiteSpace(DisplayName) && DisplayName != Wxid;
    public string Caption => HasName ? DisplayName : Placeholder ? "待匹配会话" : "昵称待同步";
    public string Kind => Placeholder ? "待匹配" : IsGroup ? "群聊" : "私聊";
    public string Avatar => HasName ? StringInfo.GetNextTextElement(DisplayName).ToUpperInvariant() : IsGroup ? "群" : "人";
    public int ColorIndex => (int)(Wxid.Aggregate(17u, (h, c) => unchecked(h * 31 + c)) % 5);
    public bool Changed => Saved != IsSecret;
    private bool _isSecret;
    public bool IsSecret
    {
        get => _isSecret;
        set
        {
            if (_isSecret == value) return;
            _isSecret = value;
            PropertyChanged?.Invoke(this, new(nameof(IsSecret)));
            PropertyChanged?.Invoke(this, new(nameof(Changed)));
        }
    }
    public event PropertyChangedEventHandler? PropertyChanged;
}

// Session IDs are the identity. Names can arrive later, change, or be shared.
public sealed class SessionRoster
{
    public IReadOnlyList<SessionItemModel> Rows { get; private set; } = Array.Empty<SessionItemModel>();
    public int RealCount => Rows.Count(r => !r.Placeholder);
    public int Selected => Rows.Count(r => r.IsSecret);
    public bool Dirty => Rows.Any(r => r.Changed);
    public event Action? SelectionChanged;

    public void Clear() => Replace([]);

    public void Merge(JsonArray sessions, bool ready)
    {
        // Resolve duplicates within this snapshot before considering cached names.
        var incoming = new Dictionary<string, (string Name, bool Placeholder, bool Saved)>(StringComparer.Ordinal);
        foreach (var data in sessions.OfType<JsonObject>())
        {
            var id = data["wxid"]?.ToString().Trim();
            if (string.IsNullOrEmpty(id)) continue;
            var name = data["display_name"]?.ToString().Trim() ?? "";
            if (name == id) name = "";
            var placeholder = data["is_placeholder"]?.GetValue<bool>() ?? (!ready && name.Length == 0);
            var saved = data["is_secret"]?.GetValue<bool>() == true;
            if (incoming.TryGetValue(id, out var duplicate))
            {
                if (name.Length == 0 || (!duplicate.Placeholder && duplicate.Name.Length > 0))
                    name = duplicate.Name;
                placeholder &= duplicate.Placeholder;
                saved |= duplicate.Saved;
            }
            incoming[id] = (name, placeholder, saved);
        }

        var previous = Rows.ToDictionary(r => r.Wxid, StringComparer.Ordinal);
        var merged = new List<SessionItemModel>(incoming.Count);
        foreach (var (id, row) in incoming)
        {
            previous.TryGetValue(id, out var old);
            merged.Add(new SessionItemModel
            {
                Wxid = id, DisplayName = row.Name.Length == 0 && old?.HasName == true ? old.DisplayName : row.Name,
                Placeholder = row.Placeholder, Saved = row.Saved,
                IsSecret = old?.Changed == true ? old.IsSecret : row.Saved
            });
        }

        // Preserve pending additions and removals even while a list is being rebuilt.
        foreach (var item in Rows.Where(r => r.Changed && !incoming.ContainsKey(r.Wxid)))
        {
            merged.Add(new SessionItemModel
            {
                Wxid = item.Wxid, DisplayName = item.DisplayName, Placeholder = true,
                Saved = item.Saved, IsSecret = item.IsSecret
            });
        }
        Replace(merged);
    }

    // Use the submitted IDs as the baseline. A user may have kept editing
    // checkboxes while the save request was in flight.
    public void AcceptSaved(IReadOnlyCollection<string> ids)
    {
        var submitted = new HashSet<string>(ids, StringComparer.Ordinal);
        var rows = new List<SessionItemModel>(Rows.Count);
        foreach (var item in Rows)
        {
            bool saved = submitted.Remove(item.Wxid);
            if (item.Placeholder && !saved && !item.IsSecret) continue;
            rows.Add(item.Saved == saved ? item : new SessionItemModel
            {
                Wxid = item.Wxid, DisplayName = item.DisplayName, Placeholder = item.Placeholder,
                Saved = saved, IsSecret = item.IsSecret
            });
        }
        // A refresh during the save may have dropped a previously clean row.
        foreach (var id in submitted)
        {
            rows.Add(new SessionItemModel { Wxid = id, DisplayName = "", Placeholder = true, Saved = true, IsSecret = true });
        }
        Replace(rows);
    }

    public string Add(string input)
    {
        string id = input.Trim();
        if (id.Length == 0) return "请输入微信 ID 或备注。";
        var entry = Rows.FirstOrDefault(x => x.Wxid.Equals(id, StringComparison.OrdinalIgnoreCase));
        if (entry == null)
        {
            var names = Rows.Where(x => x.HasName && x.DisplayName == id).Take(2).ToArray();
            if (names.Length > 1) return "有多位同名联系人，请使用微信 ID 添加。";
            entry = names.FirstOrDefault();
        }
        if (entry != null) entry.IsSecret = true;
        else
        {
            var added = new SessionItemModel { Wxid = id, DisplayName = "", IsSecret = true, Placeholder = true };
            Replace([added, .. Rows]);
        }
        return "";
    }

    public List<SessionItemModel> Filter(string query, bool privateOnly, bool selectedOnly)
    {
        var keyword = query.Trim();
        return Rows.Where(x => (!privateOnly || x.IsSecret || !x.IsGroup) &&
                    (!selectedOnly || x.IsSecret) &&
                    (x.DisplayName.Contains(keyword, StringComparison.OrdinalIgnoreCase) ||
                     x.Wxid.Contains(keyword, StringComparison.OrdinalIgnoreCase)))
            .OrderByDescending(x => x.IsSecret).ToList();
    }

    private void Replace(List<SessionItemModel> entries)
    {
        foreach (var item in Rows) item.PropertyChanged -= OnItemChanged;
        Rows = entries;
        foreach (var item in Rows) item.PropertyChanged += OnItemChanged;
    }

    private void OnItemChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(SessionItemModel.IsSecret)) SelectionChanged?.Invoke();
    }
}
