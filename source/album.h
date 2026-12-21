/*
 * CONFIGURA TU ALBUM (usa solo ASCII: la fuente de la 3DS no tiene tildes)
 *
 * - Pistas: copia los .mp3 o .wav a la carpeta romfs/. Pueden mezclarse.
 *   El WAV debe ser PCM de 16 bits. El MP3 puede ser CBR o VBR.
 * - Portada: pon assets/cover.jpg. Se usa como icono (y como banner).
 * - Edita TRACKS con el nombre exacto de cada archivo y el titulo que quieres ver.
 * - Maximo 20 pistas.
 */
#ifndef ALBUM_H
#define ALBUM_H

#define ALBUM_TITLE  "Cowboys From Hell"
#define ALBUM_ARTIST "Pantera"
#define ALBUM_DIR    "romfs:/"

typedef struct {
    const char *title;   /* lo que se ve en pantalla */
    const char *file;    /* archivo dentro de romfs/ */
} Track;

static const Track TRACKS[] = {
    { "Cowboys From Hell",  "01.mp3" },
    { "Primal Concrete Sledge",  "02.mp3" },
    { "Psycho Holiday", "03.mp3" },
    { "Heresy", "04.mp3" },
    { "Cemetery Gates", "05.mp3" },
    { "Domination", "06.mp3" },
    { "Shattered", "07.mp3" },
    { "Clash With Reality", "08.mp3" },
    { "Medicine Man", "09.mp3" },
    { "Message In Blood", "10.mp3" },
    { "The Sleep", "11.mp3" },
    { "The Art Of Shredding", "12.mp3" },
};

#define NUM_TRACKS ((int)(sizeof(TRACKS) / sizeof(TRACKS[0])))

#endif
