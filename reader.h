// Titre d'une page (le mode lecture a ete retire en b0.043-24 ; sa derniere version est dans backup/b0.043-23).
// Aucune dependance a la console : teste sur PC par tests/reader-test.cpp.
#include <cctype>
#include <string>

namespace reader {

static std::string lower(std::string s) {
    for (char &c : s) c = tolower((unsigned char) c);
    return s;
}

// Titre de la page sur une seule ligne, sans balise (les entites HTML sont gardees telles quelles)
static std::string title(const std::string &html) {
    // le titre est au debut : inutile de parcourir toute la page
    const std::string low = lower(html.substr(0, 200000));
    size_t a = low.find("<title");
    if (a == std::string::npos || (a = low.find('>', a)) == std::string::npos) return "";
    const size_t b = low.find("</title", ++a);
    if (b == std::string::npos) return "";
    std::string out;
    for (size_t i = a; i < b && out.size() < 90; i++) {
        const unsigned char c = html[i];
        if (c == '<' || c == '>') continue;
        if (isspace(c)) { if (!out.empty() && out.back() != ' ') out += ' '; }
        else out += (char) c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    // ne pas couper au milieu d'un caractere UTF-8
    if (out.size() >= 90) {
        while (!out.empty() && ((unsigned char) out.back() & 0xc0) == 0x80) out.pop_back();
        if (!out.empty() && ((unsigned char) out.back() & 0xc0) == 0xc0) out.pop_back();
    }
    return out;
}
}
