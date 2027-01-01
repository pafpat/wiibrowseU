// QR code de la page affichee, pour l'ouvrir sur un telephone (bibliotheque qrcodegen de Project Nayuki, MIT)
#include "qrcodegen/qrcodegen.hpp"

static void drawQr(const std::string &url) {
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 20, 40, 70, 210);
    const SDL_Rect shade = {0, 80, 1280, 640};
    SDL_RenderFillRect(ren, &shade);
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
    const SDL_Rect card = {370, 90, 540, 570};
    SDL_RenderFillRect(ren, &card);
    try {
        const qrcodegen::QrCode code = qrcodegen::QrCode::encodeText(url.c_str(), qrcodegen::QrCode::Ecc::LOW);
        const int size = code.getSize(), dot = std::max(1, 480 / (size + 8)); // marge blanche de 4 carres
        const int left = 640 - size * dot / 2, top = 340 - size * dot / 2;
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                if (code.getModule(x, y)) {
                    const SDL_Rect r = {left + x * dot, top + y * dot, dot, dot};
                    SDL_RenderFillRect(ren, &r);
                }
    } catch (const std::exception &) {
        centered(tr("Address too long", "Adresse trop longue"), {370, 310, 540, 60}, {0, 0, 0, 255});
    }
    centered(tr("Scan with your phone. Touch to close.", "Scanne avec ton téléphone. Touche pour fermer."), {370, 600, 540, 50}, {0, 0, 0, 255});
}
