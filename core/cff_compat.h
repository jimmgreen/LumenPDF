// Included by the MuPDF 1.28.4 font loader, before pdf_make_width_table.
// OpenType/CFF subsets sometimes use the new, dense glyph indices as PDF
// codes while retaining the original sparse CIDs in the CFF charset. MuPDF
// extracts bare CFF, for which FreeType expects CIDs, not OpenType indices.
#include FT_CID_H

static void lpdf_check_cff_subset(fz_context *ctx, pdf_font_desc *font,
    pdf_obj *file_type, pdf_obj *encoding, pdf_obj *unicode, pdf_obj *cid_map)
{
    FT_Face face;
    unsigned short *map;
    unsigned int count, gid, cid, missing = 0, mapped = 0, han = 0;
    unsigned char present[65536 / 8];
    pdf_cmap *ucs = font->to_unicode;

    if (file_type != PDF_NAME(FontFile3) || !font->is_embedded ||
        font->cid_to_gid || font->to_ttf_cmap || !ucs || ucs->usecmap ||
        (cid_map && !pdf_name_eq(ctx, cid_map, PDF_NAME(Identity))) ||
        (!pdf_name_eq(ctx, encoding, PDF_NAME(Identity_H)) &&
         !pdf_name_eq(ctx, encoding, PDF_NAME(Identity_V))) ||
        !pdf_is_stream(ctx, unicode))
        return;

    face = fz_font_ft_face(ctx, font->font);
    if (!face || !FT_IS_CID_KEYED(face) || face->num_glyphs < 2 || face->num_glyphs > 65536)
        return;

    // In a bare CID-keyed CFF, num_glyphs is max CID + 1. The CID service
    // stops at the real end of the compact CharStrings index.
    memset(present, 0, sizeof(present));
    fz_ft_lock(ctx);
    for (count = 0; count < (unsigned int)face->num_glyphs; ++count)
    {
        if (FT_Get_CID_From_Glyph_Index(face, count, &cid) || cid > 65535)
            break;
        if (present[cid >> 3] & (1u << (cid & 7)))
        {
            fz_ft_unlock(ctx);
            return;
        }
        present[cid >> 3] |= (unsigned char)(1u << (cid & 7));
    }
    fz_ft_unlock(ctx);
    if (count < 2 || count == (unsigned int)face->num_glyphs)
        return;

    // Require a coherent compact code space and missing CIDs for Han text.
    // A real sparse CID outside the compact range rules out this workaround.
    // MuPDF stores each kind of mapping sorted by input code. Bound the
    // scan by the actual subset size, even for small per-page subsets.
    if ((ucs->rlen && ucs->ranges[ucs->rlen - 1].high >= count) ||
        (ucs->xlen && ucs->xranges[ucs->xlen - 1].high >= count) ||
        (ucs->mlen && ucs->mranges[ucs->mlen - 1].low >= count))
        return;
    for (gid = 1; gid < count; ++gid)
    {
        int u = pdf_lookup_cmap(ucs, gid);
        if (u <= 0 || u == 0xfffd)
            continue;
        ++mapped;
        if ((u >= 0x3400 && u <= 0x4dbf) || (u >= 0x4e00 && u <= 0x9fff) ||
            (u >= 0x20000 && u <= 0x323af))
        {
            ++han;
            if (!(present[gid >> 3] & (1u << (gid & 7))))
                ++missing;
        }
    }
    // Don't reinterpret an otherwise valid font for a few missing glyphs.
    if (missing < 2 || missing * 2 < han || mapped * 2 < count - 1)
        return;

    // Only the in-memory font descriptor changes. Keep the PDF, ToUnicode
    // and the original advance widths indexed by the original codes.
    map = fz_malloc_array(ctx, count, unsigned short);
    fz_ft_lock(ctx);
    for (gid = 0; gid < count; ++gid)
    {
        if (FT_Get_CID_From_Glyph_Index(face, gid, &cid) || cid > 65535)
            break;
        map[gid] = (unsigned short)cid;
    }
    fz_ft_unlock(ctx);
    if (gid != count)
    {
        fz_free(ctx, map);
        return;
    }
    font->cid_to_gid = map;
    font->cid_to_gid_len = count;
    font->size += count * sizeof(*map);
}
