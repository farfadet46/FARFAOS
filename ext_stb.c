/* ext_stb.c - images JPEG, PNG, GIF et BMP : stb_image (domaine public / MIT, lib/stb_image.h)
 * Fait partie du module complémentaire (chargé après le noyau, voir ext.c). */
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_SIMD
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_PNM
#define STBI_NO_PIC
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STB_IMAGE_IMPLEMENTATION
#include "lib/stb_image.h"
const unsigned ext_build_id = BUILD_ID;      /* doit être celui du noyau (ext.c) */
