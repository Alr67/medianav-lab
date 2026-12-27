/* SPDX-License-Identifier: MIT */
/* Host-side test phone. The guest only receives these screens as H.264. */
#include <stdio.h>
#include "raster.h"

static Color pixels[LAB_HEIGHT * LAB_WIDTH];

static void screen(int reconnected, int played)
{
    const Color base = RGB(11, 20, 32), card = RGB(25, 41, 58), slate = RGB(44, 64, 86);
    const Color white = RGB(245, 249, 253), gray = RGB(175, 199, 222), green = RGB(99, 233, 195);
    const Color accent = reconnected ? green : RGB(145, 193, 255);
    raster_begin(pixels);
    fill((LabRect){0, 0, 800, 480}, base);
    round_fill((LabRect){34, 26, 26, 40}, 6, accent);
    round_fill((LabRect){37, 29, 20, 31}, 3, base);
    line(44, 63, 50, 63, 2, base);
    text(78, 55, TITLE, "Téléphone simulé", white);
    round_fill((LabRect){593, 26, 177, 42}, 21, card);
    disk(615, 47, 5, green);
    text(631, 52, CAPTION, "PROJECTION USB", white);

    round_fill((LabRect){30, 94, 740, 238}, 24, card);
    text(60, 140, CAPTION, reconnected ? "02    RECONNEXION" : "01    CONNEXION", accent);
    text(58, 205, DISPLAY, played ? "Signal envoyé" :
         reconnected ? "De retour !" : "Prêt pour le test", white);
    text(60, 255, BODY, played ? "Un son de 400 Hz pendant une demi-seconde." :
         reconnected ? "Le poste est resté allumé." : "Touchez un bouton pour essayer la liaison.", gray);
    text(60, 285, BODY, reconnected ? "Terminez pour retrouver le tableau de bord." :
         "La coupure sera suivie d'une reconnexion.", gray);

    disk(643, 213, 87, slate);
    disk(643, 213, 71, base);
    const int heights[] = {7, 18, 30, 14, 43, 26, 35, 18, 7};
    for (int i = 0; i < 9; ++i) {
        int h = played ? heights[i] : heights[i] / 2;
        round_fill((LabRect){591 + i * 12, 213 - h, 8, 2 * h}, 4, played ? green : accent);
    }

    round_fill((LabRect){30, 360, 352, 88}, 20, accent);
    text(77, 412, TITLE, played ? "Rejouer le son" : "Tester le son", base);
    for (int i = 0; i < 3; ++i) {
        int h = i == 1 ? 14 : 7;
        round_fill((LabRect){304 + i * 9, 404 - h, 5, 2 * h}, 2, base);
    }
    round_fill((LabRect){410, 360, 360, 88}, 20, slate);
    text(442, 412, TITLE, reconnected ? "Retour au poste" : "Simuler la coupure", white);
    line(708, 404, 732, 404, 3, white);
    line(722, 394, 732, 404, 3, white);
    line(722, 414, 732, 404, 3, white);
}

int main(void)
{
    for (int connection = 0; connection < 2; ++connection)
        for (int played = 0; played < 2; ++played) {
            screen(connection, played);
            if (fwrite(pixels, sizeof(pixels), 1, stdout) != 1)
                return 1;
        }
    return fflush(stdout) == EOF;
}
