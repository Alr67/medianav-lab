/* SPDX-License-Identifier: MIT */
/* Host-side test phone. The guest only receives these screens as H.264. */
#include <stdio.h>
#include "raster.h"

static Color pixels[LAB_HEIGHT * LAB_WIDTH];

static void screen(int index)
{
    int reconnected = index >= 2, played = index % 2;
    const Color base = RGB(11, 20, 32), card = RGB(25, 41, 58), slate = RGB(44, 64, 86);
    const Color white = RGB(245, 249, 253), gray = RGB(175, 199, 222), green = RGB(99, 233, 195);
    const Color accent = reconnected ? green : RGB(145, 193, 255);
    raster_begin(pixels);
    fill((LabRect){0, 0, 800, 480}, base);
    /* A second tap here lands on the dashboard title, away from Quitter. */
    round_fill((LabRect){30, 19, 215, 54}, 14, slate);
    line(54, 46, 74, 46, 2, white);
    line(54, 46, 62, 38, 2, white);
    line(54, 46, 62, 54, 2, white);
    text(92, 52, BUTTON, "Voir le poste", white);
    round_fill((LabRect){514, 26, 26, 40}, 6, accent);
    round_fill((LabRect){517, 29, 20, 31}, 3, base);
    line(524, 63, 530, 63, 2, base);
    text(558, 55, TITLE, "Téléphone simulé", white);

    round_fill((LabRect){30, 94, 740, 238}, 24, card);
    if (index == 4) {
        text(60, 140, CAPTION, "NAVIGATION SIMULÉE", green);
        text(58, 205, DISPLAY, "Dans 300 m", white);
        text(60, 250, TITLE, "Tournez à droite", white);
        text(60, 290, BODY, "Consigne fictive envoyée par le téléphone.", gray);
        round_fill((LabRect){556, 126, 174, 174}, 32, green);
        line(611, 252, 611, 193, 16, base);
        line(611, 193, 682, 193, 16, base);
        line(656, 167, 682, 193, 14, base);
        line(656, 219, 682, 193, 14, base);
        round_fill((LabRect){30, 360, 740, 88}, 20, slate);
        text(315, 412, TITLE, "Retour au test", white);
        return;
    }
    if (reconnected) {
        round_fill((LabRect){262, 19, 236, 54}, 14, slate);
        text(289, 52, BUTTON, "Simuler la coupure", white);
    }
    text(60, 140, CAPTION, reconnected ? "RECONNEXION USB" : "CONNEXION USB", accent);
    text(58, 205, DISPLAY, played ? "Test terminé" :
         reconnected ? "De retour !" : "Prêt pour le test", white);
    text(60, 255, BODY, played ? "Bip envoyé au poste." :
         reconnected ? "La liaison USB est rétablie." : "Envoyez un bip au poste pour tester le son.", gray);
    text(60, 285, BODY, played ? "Le téléphone a reçu le signal du micro simulé." :
         "Micro simulé, sans accès au micro du PC.", gray);

    disk(643, 213, 87, slate);
    disk(643, 213, 71, base);
    const int heights[] = {7, 18, 30, 14, 43, 26, 35, 18, 7};
    for (int i = 0; i < 9; ++i) {
        int h = played ? heights[i] : heights[i] / 2;
        round_fill((LabRect){591 + i * 12, 213 - h, 8, 2 * h}, 4, played ? green : accent);
    }

    round_fill((LabRect){30, 360, 352, 88}, 20, accent);
    text(played ? 124 : 64, 412, TITLE, played ? "Refaire le test" : "Tester le son et le micro", base);
    round_fill((LabRect){410, 360, 360, 88}, 20, slate);
    text(442, 412, TITLE, reconnected ? "Terminer" : "Simuler la coupure", white);
    line(708, 404, 732, 404, 3, white);
    line(722, 394, 732, 404, 3, white);
    line(722, 414, 732, 404, 3, white);
}

int main(void)
{
    for (int i = 0; i < 5; ++i) {
        screen(i);
        if (fwrite(pixels, sizeof(pixels), 1, stdout) != 1)
            return 1;
    }
    return fflush(stdout) == EOF;
}
