// Mode asymetrique : la tele affiche le site en plein ecran, le GamePad sert de telecommande.
// Le portage de SDL copie l'image d'une fenetre vers la tele, le GamePad ou les deux selon les
// options de la fenetre, et n'echange les ecrans que si PREVENT_SWAP est absent. On change donc ces
// options entre les deux dessins d'une meme image. SDL ne le permet pas officiellement : on ecrit
// dans le debut de sa structure, apres avoir verifie qu'elle a bien la forme attendue.
// Mode mis de cote (demande de l'utilisateur) : tout le code reste, remettre true pour le reactiver
static const bool ASYM_ENABLED = false;

struct WindowHead {
    const void *magic;
    Uint32 id;
    char *title;
    SDL_Surface *icon;
    int x, y, w, h, min_w, min_h, max_w, max_h;
    Uint32 flags;
};
static Uint32 *windowFlags(SDL_Window *win) {
    WindowHead *head = (WindowHead *) win;
    int w = 0, h = 0;
    SDL_GetWindowSize(win, &w, &h);
    if (head->id != SDL_GetWindowID(win) || head->w != w || head->h != h || head->flags != SDL_GetWindowFlags(win)) return nullptr;
    return &head->flags;
}

enum Screen { BOTH_SCREENS, TV_DRAWING, GAMEPAD_ONLY_SCREEN, TV_ONLY_SCREEN };
static Uint32 *screenFlags = nullptr;
static Uint32 plainFlags = 0;
static void useScreen(Screen s) {
    if (!screenFlags) return;
    *screenFlags = plainFlags | (s == TV_DRAWING ? SDL_WINDOW_WIIU_TV_ONLY | SDL_WINDOW_WIIU_PREVENT_SWAP :
                                 s == GAMEPAD_ONLY_SCREEN ? SDL_WINDOW_WIIU_GAMEPAD_ONLY :
                                 s == TV_ONLY_SCREEN ? SDL_WINDOW_WIIU_TV_ONLY : 0);
}

// Boutons de la telecommande (ecran du GamePad)
static const SDL_Rect trackpad = {16, 96, 936, 572};
static std::vector<Widget> remoteButtons(bool video) {
    std::vector<Widget> out;
    int y = 96;
    auto add = [&](const std::string &label, const char *action) {
        out.push_back({{972, y, 292, 64}, label, action, 1});
        y += 72;
    };
    add(tr("Page up", "Monter"), "up");
    add(tr("Page down", "Descendre"), "down");
    add("Zoom +", "zoomin");
    add("Zoom -", "zoomout");
    add(tr("Tools", "Outils"), "tools");
    if (video) add(tr("Play video (-)", "Lire la vidéo (-)"), "video");
    add(tr("Normal screen (Y)", "Écran normal (Y)"), "leave");
    return out;
}
