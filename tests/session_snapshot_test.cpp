#include "session_snapshot.h"

#include <iostream>

using namespace wpx;

#define CHECK(expression) do { if (!(expression)) { \
    std::cerr << "Line " << __LINE__ << ": " #expression "\n"; return 1; \
} } while (false)

int main() {
    int main_list = 0;
    int other_list = 0;
    SessionSnapshot snap;
    snap.SetSelection({"wxid_saved", "备注"});
    const auto waiting = snap.List();
    CHECK(!waiting.session_ready && waiting.sessions.size() == 2);
    CHECK(waiting.sessions[0].is_placeholder && waiting.sessions[1].is_placeholder);
    CHECK(waiting.sessions[0].is_secret && waiting.sessions[1].is_secret);
    snap.SetSelection({"备注", "wxid_saved"});
    CHECK(waiting.session_revision == snap.revision);

    SessionRows rows;
    rows.Add("wxid_a", "", false);
    rows.Add("wxid_a", "备注", true);
    rows.Add("wxid_b", "备注", true);
    rows.Add("wxid_c", "", false);
    rows.Add("gh_example", "服务号", false);
    rows.Add("room@chatroom", "群聊", false);
    CHECK(snap.Publish(&main_list, rows, 5, 2));
    CHECK(snap.total == 5 && snap.hidden == 2 && snap.waiting_for_names);
    const auto first = snap.List();
    CHECK(first.session_ready && first.session_revision > waiting.session_revision);
    CHECK(snap.data.rows.size() == 4 && first.sessions.size() == 5);
    CHECK(first.sessions[0].display_name == "备注" && first.sessions[0].is_secret);
    CHECK(first.sessions[1].is_secret && !first.sessions[1].is_placeholder);
    CHECK(first.sessions[2].display_name == "wxid_c" && !first.sessions[2].is_secret);
    CHECK(first.sessions.back().wxid == "wxid_saved" && first.sessions.back().is_placeholder);

    SessionRows reordered;
    for (auto it = rows.rows.rbegin(); it != rows.rows.rend(); ++it) {
        reordered.Add(it->first, it->second, false);
    }
    CHECK(snap.Publish(&main_list, reordered, 5, 0));
    CHECK(snap.revision == first.session_revision && snap.hidden == 0);
    reordered.Add("wxid_c", "新昵称", false);
    CHECK(snap.Publish(&main_list, reordered, 5, 2));
    CHECK(snap.revision > first.session_revision && !snap.waiting_for_names);
    const auto title_revision = snap.revision;

    SessionRows official;
    official.Add("gh_channel", "公众号", true);
    CHECK(!snap.Publish(&other_list, official, 100, 0));
    SessionRows groups;
    groups.Add("another@chatroom", "群聊", false);
    CHECK(!snap.Publish(&other_list, groups, 1, 0));
    SessionRows single;
    single.Add("wxid_c", "新昵称", false);
    CHECK(!snap.Publish(&other_list, single, 1, 0));
    CHECK(!snap.Clear(&other_list));
    CHECK(snap.total == 5 && snap.hidden == 2 && snap.revision == title_revision);
    snap.SetSelection({"wxid_a"});
    CHECK(snap.hidden == 0);
    CHECK(snap.Publish(&main_list, single, 1, 0));
    CHECK(snap.data.rows.size() == 1 && snap.total == 1 && snap.hidden == 0);
    const auto before_selection = snap.revision;
    snap.SetSelection({"wxid_c", "新昵称"});
    CHECK(snap.revision > before_selection);
    CHECK(snap.List().sessions.size() == 1 && snap.List().sessions[0].is_secret);
    CHECK(snap.Clear(&main_list) && !snap.Ready() && snap.total == 0);
    CHECK(snap.Publish(&main_list, groups, 1, 0) && snap.Ready());

    SessionRows large;
    for (size_t i = 0; i < SessionRows::kLimit + 10; ++i) {
        large.Add("wxid_" + std::to_string(i), "", false);
    }
    CHECK(large.rows.size() == SessionRows::kLimit);
    CHECK(large.index.size() == large.rows.size());

    SessionRefresh refresh;
    CHECK(refresh.Request(0, false, false));
    CHECK(!refresh.Request(1, false, false));
    for (unsigned i = 1; i < 5; ++i) CHECK(refresh.Request(i * 10000, false, false));
    CHECK(!refresh.Request(60000, false, false));
    CHECK(refresh.Request(60000, false, true));
    CHECK(!refresh.Request(60001, false, false));
    CHECK(!refresh.Request(90000, true, false));
    CHECK(refresh.Request(90001, false, false));
    CHECK(refresh.Request(90002, true, true));
    return 0;
}
