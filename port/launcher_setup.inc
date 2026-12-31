/*
 * Ascension-R -- --setup: the first set-up with no window (issue #135). Part of launcher.cpp, which includes it.
 *
 * Its texts are in English: RecompLauncher shows a game's own texts as they are written, and scripts/lang.py does not
 * read this file. What the launcher's own functions say is in English too, with no language set here.
 */
/* RecompLauncher's Easy Setup runs it (`prepare` in recomplauncher.json) after an install and after every new release,
 * and shows the lines "progress <0 to 1> <text>". It links the player's folder, decrypts the game with RPCS3 and builds
 * its code, as the window does. What is there already is kept: nothing left to do ends in "Already built" within
 * seconds, and the number stays the same until there is. A build that was stopped goes on from where it was.
 *
 * "wrong-input <id> <why>" names the file of the player's that will not do, by its id in recomplauncher.json. */
static void setup_say(double at, const wchar_t* what)
{
    static char was[700];
    char line[700];
    snprintf(line, sizeof line, "progress %.3f %s", at, U8(what));
    if (!strcmp(line, was)) return;
    snprintf(was, sizeof was, "%s", line);
    printf("%s\n", line);
    fflush(stdout);
}

/* The reason last: the player is shown the last lines. input: the id of what is wrong, or NULL. */
static int setup_fail(const char* input, const wchar_t* why)
{
    fflush(stderr);
    if (input) printf("wrong-input %s %s\n", input, U8(why));
    else printf("%s\n", U8(why));
    fflush(stdout);
    return 1;
}

static void setup_path(const char* s, wchar_t* out)
{
    out[0] = 0;
    if (!s || !*s || !MultiByteToWideChar(CP_UTF8, 0, s, -1, out, GAME_PATH_MAX)) return;
    path_slashes(out);
    for (size_t k = wcslen(out); k > 3 && out[k - 1] == L'\\';) out[--k] = 0;
}

static int setup_there(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

/* The update of that title in what the player chose: its folder, its USRDIR, or an RPCS3 folder that has it. */
static int setup_update(const wchar_t* given, const char* id, wchar_t* out)
{
    const std::wstring g = given, t = W(id);
    const size_t up = g.find_last_of(L'\\');
    for (const std::wstring& p : { g, up == std::wstring::npos ? g : g.substr(0, up), g + L"\\" + t, g + L"\\game\\" + t,
                                   g + L"\\dev_hdd0\\game\\" + t }) {
        static GameInfo u;
        if (!setup_there(p + L"\\USRDIR") || !game_read_info(p.c_str(), &u) || strcmp(u.title_id, id)) continue;
        swprintf(out, GAME_PATH_MAX, L"%ls", p.c_str());
        return 1;
    }
    return 0;
}

/* game: the player's folder, or NULL for the one set before. The rest may be NULL: update, a disc's update; rap, the
 * license of the digital release; rpcs3, an RPCS3 folder (or its rpcs3.exe). fetch: RPCS3 may be downloaded when there
 * is none, and is removed again after the decrypting. */
extern "C" int gowa_setup_cli(const char* game, const char* update, const char* rap, const char* rpcs3, int fetch)
{
    static wchar_t dir[GAME_PATH_MAX], upd[GAME_PATH_MAX], root[GAME_PATH_MAX], why[GAME_PATH_MAX + 600];
    const size_t N = sizeof why / sizeof why[0];
    setup_say(0.01, L"Checking your copy of the game");
    game_links();
    setup_path(rpcs3, root);
    if (root[0]) {
        const size_t k = wcslen(root);
        if (k > 10 && !_wcsicmp(root + k - 10, L"\\rpcs3.exe")) root[k - 10] = 0;
        if (!setup_there(std::wstring(root) + L"\\rpcs3.exe") && !setup_there(std::wstring(root) + L"\\dev_hdd0"))
            return setup_fail("rpcs3", L"No RPCS3 in that folder. Choose the one that holds rpcs3.exe or dev_hdd0.");
        game_note_rpcs3(root);
    }
    setup_path(game, dir);
    setup_path(update, upd);
    if (dir[0]) {
        static GameInfo g;
        game_locate(dir, &g);
        if (upd[0] && g.disc && g.title_id[0]) {
            static wchar_t u[GAME_PATH_MAX];
            if (!setup_update(upd, g.title_id, u)) {
                swprintf(why, N, L"That folder is not the update of %ls. Choose dev_hdd0\\game\\%ls in your RPCS3 folder.",
                         W(g.title_id), W(g.title_id));
                return setup_fail("update", why);
            }
            swprintf(upd, GAME_PATH_MAX, L"%ls", g.dir);
            game_probe_pair(upd, u, &g);
        }
        s_game.g = g;
        if (g.state >= GAME_NO_ELF && !(g.state == GAME_OTHER_BUILD && g.other_version) && !game_use(g))
            return setup_fail(NULL, s_game.note);
    } else {
        game_refresh();
    }
    if (s_game.g.state == GAME_NONE)
        return setup_fail("game", L"God of War: Ascension is not in that folder. For a disc, choose the folder that holds "
                                  L"PS3_GAME; for the digital release, dev_hdd0\\game\\NPUA80918 in your RPCS3 folder.");
    if (s_game.g.state < GAME_NO_ELF || s_game.g.state == GAME_OTHER_BUILD) {
        game_status(why, N);
        const int its_update = s_game.g.disc && (s_game.g.disc_lack == DISC_NO_UPDATE ||
                                                 (s_game.g.state == GAME_OTHER_BUILD && s_game.g.other_version));
        return setup_fail(its_update ? "update" : "game", why);
    }

    int moving = 0;   /* whether the number has begun to move: it is a build from there on */
    if (s_game.g.state == GAME_NO_ELF) {
        const int disc = s_game.g.disc;
        const wchar_t* in = disc ? s_game.g.update : s_game.g.dir;
        swprintf(why, N, L"%ls\\rpcs3.exe", root);
        if (root[0] && setup_there(why)) swprintf(s_prep.rpcs3, GAME_PATH_MAX, L"%ls", why);
        else game_find_rpcs3(in, s_prep.rpcs3, GAME_PATH_MAX);
        if (!disc) {
            setup_path(rap, s_prep.rap);
            if (!s_prep.rap[0] && !(root[0] && game_find_rap(why, s_game.g.title_id, s_prep.rap, GAME_PATH_MAX)))
                game_find_rap(game_rpcs3_slot(in), s_game.g.title_id, s_prep.rap, GAME_PATH_MAX);
            if (!s_prep.rap[0] || !setup_there(s_prep.rap))
                return setup_fail("rap", L"The digital release needs its license file, which RPCS3 keeps in "
                                         L"dev_hdd0\\home\\00000001\\exdata. Its name ends in .rap.");
        }
        if (!s_prep.rpcs3[0] && !fetch)
            return setup_fail("rpcs3", L"The game is encrypted and RPCS3 decrypts it. Choose your RPCS3 folder, or turn on "
                                       L"the download of RPCS3.");
        data_file(s_prep.data, GAME_PATH_MAX, L"");
        swprintf(s_prep.game, GAME_PATH_MAX, L"%ls", s_game.g.dir);
        swprintf(s_prep.update, GAME_PATH_MAX, L"%ls", s_game.g.update);
        s_prep.disc = disc;
        s_prep.err[0] = 0;
        memset((void*)&s_prep.progress, 0, sizeof s_prep.progress);
        s_prep.thread = CreateThread(NULL, 0, prepare_thread, NULL, 0, NULL);
        if (!s_prep.thread) return setup_fail(NULL, L"The decrypting could not be started.");
        moving = 1;
        double at = 0.02;
        do {
            float f = -1.0f;
            prep_line(why, N, &f);
            if (f > 0.0f && 0.02 + 0.07 * f > at) at = 0.02 + 0.07 * f;   /* the download; the rest takes seconds */
            setup_say(at, why);
        } while (WaitForSingleObject(s_prep.thread, 1000) == WAIT_TIMEOUT);
        CloseHandle(s_prep.thread);
        s_prep.thread = NULL;
        if (!s_prep.ok) return setup_fail(NULL, s_prep.err[0] ? s_prep.err : L"The game could not be decrypted.");
        game_refresh();
        if (s_game.g.state != GAME_OK) return setup_fail(NULL, L"The decrypted game is not where it should be.");
    }
    if (!s_rc.elf_ok) return setup_fail(NULL, L"GOWA.elf is not where the settings say.");

#ifdef PORT_GAME_MODULE
    if (!game_module_state()) game_module_check(NULL);
    const int state = game_module_state();
    if (state == 3) return setup_fail(NULL, L"There is no kit folder beside Ascension-R.exe: install this release again.");
    if (state != 0) {
        /* Never with Optimise for this PC: its training run plays the game in a window. */
        if (const char* e = kit_build_start(0)) return setup_fail(NULL, W(e));
        const double from = moving ? 0.10 : 0.02;
        double at = from;
        do {
            const double f = from + (0.99 - from) * s_kit.permille / 1000.0;
            if (f > at) at = f;
            kit_line(s_kit, why, N);
            setup_say(at, why);
        } while (WaitForSingleObject(s_kit.reader, 1000) == WAIT_TIMEOUT);
        kit_close(s_kit, INFINITE);
        if (!s_kit.done) return setup_fail(NULL, s_kit.err[0] ? s_kit.err : L"The build of the game's code stopped.");
        unsigned long e = 0;
        if (const int bad = game_module_check(&e)) {
            swprintf(why, N, bad == 6 ? L"The game's code was built, but Windows does not load it (error %lu). An antivirus or "
                                        L"Smart App Control may be blocking ascension_game.dll."
                                      : L"The game's code was built, but it is damaged on the disk (%lu).", e);
            return setup_fail(NULL, why);
        }
        moving = 1;
    }
#endif
    setup_say(1.0, moving ? L"Ready to play" : L"Already built");
    return 0;
}
