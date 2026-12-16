/*
 *  CorelDRAW page decoder, over libcdr.
 *
 *  This file is part of the Bevara filters, LGPL-2.1-or-later.
 */
#include "cdr_decode.h"
#include "page_painter.h"

#include <cstdlib>
#include <new>

#include <libcdr/libcdr.h>
#include <librevenge-stream/librevenge-stream.h>

namespace
{

bool parse(librevenge::RVNGInputStream &input, bool exchange, librevenge::RVNGDrawingInterface &painter)
{
	input.seek(0, librevenge::RVNG_SEEK_SET);
	return exchange ? libcdr::CMXDocument::parse(&input, &painter) : libcdr::CDRDocument::parse(&input, &painter);
}

CDRStatus decode(const unsigned char *data, size_t size, int page, CDRPicture *out)
{
	librevenge::RVNGStringStream input(data, (unsigned)size);
	bool exchange = false;
	if (!libcdr::CDRDocument::isSupported(&input))
	{
		input.seek(0, librevenge::RVNG_SEEK_SET);
		exchange = libcdr::CMXDocument::isSupported(&input);
		if (!exchange)
			return CDR_NOT_SUPPORTED;
	}

	PagePainter painter(page);
	parse(input, exchange, painter);
	if (!painter.surface())
		return CDR_CORRUPT;

	/* a drawing left beside its page, or clip art on an empty one: the drawing
	 * is shown, for lack of anything on the page */
	const PagePainter *shown = &painter;
	PagePainter aside(page);
	const PageBox drawn = painter.drawnBox();
	if (!drawn.empty() && !drawn.meets(painter.pageBox()))
	{
		aside.setView(drawn);
		parse(input, exchange, aside);
		if (aside.surface())
			shown = &aside;
	}

	const plutovg_surface_t *s = shown->surface();
	out->width = plutovg_surface_get_width(s);
	out->height = plutovg_surface_get_height(s);
	out->pages = painter.pages();
	out->rgb = (unsigned char *)malloc((size_t)out->width * out->height * 3);
	if (!out->rgb)
		return CDR_NO_MEMORY;
	unsigned char *to = out->rgb;
	for (int y = 0; y < out->height; ++y)
	{
		const unsigned *from = (const unsigned *)(plutovg_surface_get_data(s) + (size_t)y * plutovg_surface_get_stride(s));
		for (int x = 0; x < out->width; ++x, to += 3)
		{
			/* (the page is white and opaque: nothing left to blend) */
			to[0] = (unsigned char)(from[x] >> 16);
			to[1] = (unsigned char)(from[x] >> 8);
			to[2] = (unsigned char)from[x];
		}
	}
	return CDR_OK;
}

} // namespace

extern "C" CDRStatus cdr_decode(const unsigned char *data, size_t size, int page, CDRPicture *out)
{
	out->rgb = nullptr;
	out->width = out->height = out->pages = 0;
	if (!data || size < 12 || size > 0x7fffffff)
		return CDR_NOT_SUPPORTED;
	/* libcdr ends the reading of a damaged file with an exception: none may
	 * leave this function */
	try
	{
		return decode(data, size, page, out);
	}
	catch (const std::bad_alloc &)
	{
		return CDR_NO_MEMORY;
	}
	catch (...)
	{
		return CDR_CORRUPT;
	}
}
