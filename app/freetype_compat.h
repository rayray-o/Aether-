
#pragma once

#include <ft2build.h>
#include FT_FREETYPE_H

#ifdef __cplusplus
extern "C" {
#endif

FT_Error FT_Init_FreeType(FT_Library* library);
FT_Error FT_Done_FreeType(FT_Library library);

FT_Error FT_New_Face(
    FT_Library library,
    const char* filepathname,
    FT_Long face_index,
    FT_Face* face
);

FT_Error FT_Done_Face(FT_Face face);

FT_UInt FT_Get_Char_Index(
    FT_Face face,
    FT_ULong charcode
);

FT_Error FT_Load_Glyph(
    FT_Face face,
    FT_UInt glyph_index,
    FT_Int32 load_flags
);

#ifdef __cplusplus
}

inline FT_Error FT_New_Face(
    FT_Library* library,
    const char* filepathname,
    FT_Long face_index,
    FT_Face* face
) {
    if (!library) {
        return 1;
    }

    return FT_New_Face(
        *library,
        filepathname,
        face_index,
        face
    );
}
#endif

#ifndef FT_Load_Char
#define FT_Load_Char(face, charcode, load_flags) \
    FT_Load_Glyph( \
        (face), \
        FT_Get_Char_Index((face), (charcode)), \
        (load_flags) \
    )
#endif
