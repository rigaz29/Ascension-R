/* port/chat_box.h, for tests/test_chat_box.py. */
#include "../port/chat_box.h"
#include <stdio.h>

static int s_bad;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); s_bad = 1; } } while (0)

/* Every unit is 1 wide. */
static size_t fit(const wchar_t*, size_t n, int w) { return w < 0 ? 0 : (size_t)w < n ? (size_t)w : n; }
static std::string rows(const wchar_t* s, int first, int width)
{
    std::string out;
    for (size_t p : chat_rows(s, first, width, fit)) out += std::to_string(p) + " ";
    return out;
}

int main()
{
    ChatFile f = chat_file("on\t3\t\nmsg\t4\t1700000000\tab12\tother,match\t0\tAnna\thi\tthere\nmsg\t5\t1700000001\tme\t\t2\tBo\tyes\nmsg\t6\t17");
    CHECK(f.on && f.readers == 3 && f.match == -1 && f.lines.size() == 2);
    CHECK(f.lines[0].n == 4 && f.lines[0].other && f.lines[0].match && !f.lines[0].mine && f.lines[0].name == "Anna");
    CHECK(f.lines[0].text == "hi\tthere");
    CHECK(f.lines[1].mine && f.lines[1].got == 2 && !f.lines[1].match && !f.lines[1].other);
    CHECK(chat_file("on\t3\t0\n").match == 0 && chat_file("on\t3\t2\n").match == 2 && chat_file("on\t3\n").match == -1);
    CHECK(!chat_file("").on);

    f = chat_file("on\t2\t\nwho\ta1\t\t1 2 3\tAnna\nwho\tb2\tother\t1 2 3\tBo\nmsg\t1\t17\ta1\t\t0\tAnna\thi\n"
                  "pm\t2\t17\tb2\t\t0\tBo\tpsst\npm\t3\t17\tb2\tout\t1\tBo\tyes\npm\t4\t17\tc3\tother\t0\tCy\tgone\n");
    CHECK(f.lines.size() == 4 && !f.lines[0].priv && f.lines[1].priv && !f.lines[1].mine && f.lines[2].mine && f.lines[2].got == 1);
    CHECK(f.lines[3].key == "c3" && f.lines[3].other && f.who.size() == 2 && f.who[0].name == "Bo");
    CHECK(chat_next(f.who, "") == "b2" && chat_next(f.who, "b2") == "a1" && chat_next(f.who, "a1") == "");
    CHECK(chat_next(f.who, "c3") == "" && chat_next({}, "") == "");

    const auto view = [](std::vector<int> rows, int most, size_t skip) {
        const ChatView v = chat_view(rows, most, skip);
        return std::to_string(v.first) + "-" + std::to_string(v.end) + " " + std::to_string(v.used);
    };
    CHECK(view({}, 4, 0) == "0-0 0" && view({}, 4, 3) == "0-0 0");
    CHECK(view({1, 1, 1}, 4, 0) == "0-3 3");
    CHECK(view({1, 1, 1}, 4, 2) == "0-3 3");                /* all in view: nothing to scroll by */
    CHECK(view({1, 2, 1, 1, 1}, 4, 0) == "0-3 4");
    CHECK(view({1, 2, 1, 1, 1}, 4, 1) == "1-4 4");
    CHECK(view({1, 2, 1, 1, 1}, 4, 2) == "2-5 3");          /* one more row of the 2 would not fit */
    CHECK(view({1, 2, 1, 1, 1}, 4, 99) == "2-5 3");         /* no further than the oldest */
    CHECK(view({9, 1}, 4, 0) == "0-1 4" && view({9, 1}, 4, 1) == "1-2 1");      /* cut to the room */

    ChatBox b;
    for (const wchar_t* p = L"h\bi\x1b \x4F60"; *p; p++) b.put(*p);
    CHECK(b.text == L"hi \x4F60" && b.caret == 4);
    b.home(); b.right(); b.put(L'e');
    CHECK(b.text == L"hei \x4F60" && b.caret == 2);
    b.end(); b.put(0xD83D); b.put(0xDE00);                  /* a face, in two halves: one step, one letter */
    CHECK(b.text.size() == 7);
    b.left(); CHECK(b.caret == 5);
    b.right(); CHECK(b.caret == 7);
    b.back(); CHECK(b.text == L"hei \x4F60" && b.caret == 5);
    b.put(0xDE00); CHECK(b.text.size() == 5);               /* a half alone is none */
    b.back_word(); CHECK(b.text == L"hei " && b.caret == 4);
    b.back_word(); CHECK(b.text.empty() && !b.caret);
    b.back(); b.erase(); b.left(); b.right(); CHECK(b.text.empty() && !b.caret);
    b.paste(L"a\r\nb\tc"); CHECK(b.text == L"a  b c");
    b.home(); b.erase(); CHECK(b.text == L"  b c" && !b.caret);
    b.clear(); b.paste(std::wstring(300, L'x').c_str()); CHECK(b.text.size() == 200 && b.caret == 200);
    b.back(); b.put(0xD83D); CHECK(b.text.size() == 199);   /* no room for both halves */

    CHECK(rows(L"", 0, 10) == "0 ");
    CHECK(rows(L"short", 3, 10) == "0 ");
    CHECK(rows(L"one two three", 0, 8) == "0 8 ");
    CHECK(rows(L"one two three", 0, 7) == "0 8 ");          /* the space hangs over */
    CHECK(rows(L"one two three", 4, 8) == "0 4 8 ");
    CHECK(rows(L"longest word", 5, 8) == "0 0 8 ");         /* its word begins on the second row */
    CHECK(rows(L"abcdefghijkl", 0, 5) == "0 5 10 ");
    CHECK(rows(L"\x4F60\x4F60\x4F60\x4F60\x4F60", 1, 3) == "0 2 ");
    CHECK(rows(L"\xD83D\xDE00\xD83D\xDE00", 0, 3) == "0 2 ");
    CHECK(rows(L"\xD83D\xDE00\xD83D\xDE00", 0, 1) == "0 2 ");   /* nor in two when there is no room for one */
    CHECK(rows(L"abc", 0, 0) == "0 1 2 ");                  /* no room at all still ends */
    if (!s_bad) printf("ok\n");
    return s_bad;
}
