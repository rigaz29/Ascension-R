/*
 * Ascension-R -- the chat in the game (game_menu.cpp): its file, the box a message is written in, and rows of text
 *
 * Nothing here draws or asks Windows for anything, so tests/test_chat_box.cpp has all of it.
 */
#ifndef GOWA_CHAT_BOX_H
#define GOWA_CHAT_BOX_H

#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

/* A line of the node's chat.txt (scripts/mp_chat.py). */
struct ChatLine {
    int n = 0, got = 0;                 /* its number; how many have it, when it is ours */
    bool mine = false, other = false;   /* other: the name was another player's before */
    bool match = false;                 /* said in our match */
    bool priv = false;                  /* for one player: key and name are the other one's, whoever wrote it */
    std::string key, name, text;
};

struct ChatPlayer { std::string key, name; };      /* can be written to privately now */

struct ChatFile {
    bool on = false;
    int readers = 0, match = -1;        /* how many can read; how many of our match, -1: we are in none */
    std::vector<ChatLine> lines;
    std::vector<ChatPlayer> who;        /* those we wrote with last come first */
};

static inline ChatFile chat_file(const std::string& s)
{
    ChatFile out;
    for (size_t at = 0; at < s.size();) {
        const size_t e = s.find('\n', at);
        if (e == std::string::npos) break;          /* cut */
        std::string f[8];
        int k = 0;
        for (size_t p = at; k < 8 && p <= e; k++) {
            size_t t = k < 7 ? s.find('\t', p) : e;
            if (t == std::string::npos || t > e) t = e;
            f[k] = s.substr(p, t - p);
            p = t + 1;
        }
        at = e + 1;
        if (f[0] == "on") {
            out.on = true;
            out.readers = atoi(f[1].c_str());
            out.match = f[2].empty() ? -1 : atoi(f[2].c_str());
        } else if (f[0] == "who" && k == 5) {
            out.who.push_back({ f[1], f[4] });
        } else if ((f[0] == "msg" || f[0] == "pm") && k == 8) {
            ChatLine l;
            l.n = atoi(f[1].c_str());
            l.priv = f[0] == "pm";
            l.key = f[3];
            l.mine = l.priv ? f[4].find("out") != std::string::npos : f[3] == "me";
            l.other = f[4].find("other") != std::string::npos;
            l.match = f[4].find("match") != std::string::npos;
            l.got = atoi(f[5].c_str());
            l.name = f[6];
            l.text = f[7];
            out.lines.push_back(l);
        }
    }
    for (const ChatLine& l : out.lines)
        for (size_t i = 0; l.priv && i < out.who.size(); i++)
            if (out.who[i].key == l.key) {
                const ChatPlayer p = out.who[i];
                out.who.erase(out.who.begin() + (long)i);
                out.who.insert(out.who.begin(), p);
                break;
            }
    return out;
}

/* Whom a message goes to after to, "" being everyone (or our match): each player in turn, then everyone again. */
static inline std::string chat_next(const std::vector<ChatPlayer>& who, const std::string& to)
{
    for (size_t i = 0; i < who.size(); i++)
        if (who[i].key == to) return i + 1 < who.size() ? who[i + 1].key : std::string();
    return who.empty() || !to.empty() ? std::string() : who[0].key;
}

/* The box: one line of at most MOST units (mp_chat.py TEXT_MAX), and where the next letter goes. */
struct ChatBox {
    enum { MOST = 200 };
    std::wstring text;
    size_t caret = 0;

    static bool high(wchar_t c) { return c >= 0xD800 && c < 0xDC00; }
    static bool low(wchar_t c) { return c >= 0xDC00 && c < 0xE000; }
    size_t before(size_t i) const { return i < 2 ? 0 : low(text[i - 1]) && high(text[i - 2]) ? i - 2 : i - 1; }
    size_t after(size_t i) const
    {
        return i >= text.size() ? text.size() : i + 1 < text.size() && high(text[i]) && low(text[i + 1]) ? i + 2 : i + 1;
    }
    void clear() { text.clear(); caret = 0; }
    /* What WM_CHAR gives: a letter outside the first plane comes in two halves. */
    void put(wchar_t c)
    {
        if (c < 0x20 || c == 0x7F || text.size() >= MOST || (high(c) && text.size() + 1 >= MOST)) return;
        if (low(c) && !(caret && high(text[caret - 1]))) return;
        text.insert(caret++, 1, c);
    }
    void paste(const wchar_t* s)
    {
        for (; *s; s++) put(*s == '\t' || *s == '\r' || *s == '\n' ? L' ' : *s);
    }
    void back() { const size_t to = before(caret); text.erase(to, caret - to); caret = to; }
    void back_word()
    {
        size_t to = caret;
        while (to && text[to - 1] == L' ') to--;
        while (to && text[to - 1] != L' ') to--;
        text.erase(to, caret - to);
        caret = to;
    }
    void erase() { text.erase(caret, after(caret) - caret); }
    void left() { caret = before(caret); }
    void right() { caret = after(caret); }
    void home() { caret = 0; }
    void end() { caret = text.size(); }
};

/* What of the chat is in view: the messages first to end, counted from the newest, in used rows. rows has how many each
 * takes; most is the room, and a message taller than that is cut to it. skip: how many of the newest are scrolled past,
 * no more than brings the oldest one in. */
struct ChatView { size_t first, end; int used; };
static inline ChatView chat_view(const std::vector<int>& rows, int most, size_t skip)
{
    const auto from = [&](size_t first) {
        ChatView v = { first, first, 0 };
        for (; v.end < rows.size(); v.end++) {
            const int n = v.used ? rows[v.end] : rows[v.end] < most ? rows[v.end] : most;
            if (v.used + n > most) break;
            v.used += n;
        }
        return v;
    };
    if (skip >= rows.size()) skip = rows.empty() ? 0 : rows.size() - 1;
    ChatView v = from(skip);
    while (v.first && v.end == rows.size()) {
        const ChatView w = from(v.first - 1);
        if (w.end < rows.size()) break;
        v = w;
    }
    return v;
}

/* Where the rows of s begin. The first has less room by what stands before it. fit(p, n, w): how many of the n units at
 * p go into w. A row ends after a space, or between two letters of a script that has none. */
template <class Fit>
static std::vector<size_t> chat_rows(const std::wstring& s, int first, int width, Fit fit)
{
    std::vector<size_t> at(1, 0);
    size_t p = 0;
    for (int room = width - first; p < s.size(); room = width) {
        const size_t left = s.size() - p;
        size_t k = fit(s.c_str() + p, left, room);
        if (k >= left) break;
        size_t cut = 0;
        for (size_t i = k + 1; i-- > 0 && !cut;)        /* a space may hang over the edge */
            if (s[p + i] == L' ' || (i && i <= k && s[p + i] >= 0x2E80 && !ChatBox::low(s[p + i]))) cut = s[p + i] == L' ' ? i + 1 : i;
        if (!cut && !p && first) {                      /* the word may have a row of its own */
            at.push_back(0);
            first = 0;
            continue;
        }
        if (!cut) cut = k ? k : 1;
        if (ChatBox::low(s[p + cut < s.size() ? p + cut : p]) && p + cut < s.size()) cut = cut > 1 ? cut - 1 : cut + 1;
        p += cut;
        if (p < s.size()) at.push_back(p);
    }
    return at;
}

#endif
