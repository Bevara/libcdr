/*
 *  Draws what a librevenge import library describes on a bitmap.
 *
 *  This file is part of the Bevara filters, LGPL-2.1-or-later.
 */
#include "page_painter.h"
#include "page_fonts.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <lunasvg.h>

using librevenge::RVNGProperty;
using librevenge::RVNGPropertyList;
using librevenge::RVNGPropertyListVector;

namespace
{

const double PI = 3.14159265358979323846;
/* CorelDRAW pages are letters, posters and business cards alike: drawn at
 * this resolution, unless their longest side leaves these bounds (pixels) */
const double DPI = 150, LEAST = 900, MOST = 4096;
/* no line is thinner than this (pixels): a hairline stays visible */
const double HAIRLINE = 1;
/* of one picture, in pixels, once resized */
const int LARGEST_PICTURE = 8192;

double real(double v)
{
	return std::isfinite(v) ? v : 0;
}

/* a property that is a length, in inches; a share when it has no unit */
double length(const RVNGProperty *p, double missing = 0)
{
	if (!p)
		return missing;
	const double v = real(p->getDouble());
	switch (p->getUnit())
	{
	case librevenge::RVNG_POINT:
		return v / 72;
	case librevenge::RVNG_TWIP:
		return v / 1440;
	default:
		return v;
	}
}

double number(const RVNGProperty *p, double missing = 0)
{
	return p ? real(p->getDouble()) : missing;
}

double points(const RVNGProperty *p, double missing)
{
	if (!p)
		return missing;
	return p->getUnit() == librevenge::RVNG_INCH ? 72 * real(p->getDouble()) : real(p->getDouble());
}

bool is(const RVNGProperty *p, const char *value)
{
	return p && p->getStr() == value;
}

unsigned colour(const RVNGProperty *p, unsigned missing = 0)
{
	if (!p)
		return missing;
	const librevenge::RVNGString s = p->getStr();
	const char *c = s.cstr();
	return c && c[0] == '#' ? (unsigned)strtoul(c + 1, nullptr, 16) & 0xffffff : missing;
}

plutovg_color_t paintColour(unsigned rgb, double opacity)
{
	plutovg_color_t c;
	plutovg_color_init_rgba(&c, (float)(rgb >> 16 & 255) / 255, (float)(rgb >> 8 & 255) / 255, (float)(rgb & 255) / 255, (float)opacity);
	return c;
}

struct PathFree { void operator()(plutovg_path_t *p) const { plutovg_path_destroy(p); } };
struct SurfaceFree { void operator()(plutovg_surface_t *s) const { plutovg_surface_destroy(s); } };
typedef std::unique_ptr<plutovg_path_t, PathFree> Path;
typedef std::unique_ptr<plutovg_surface_t, SurfaceFree> Surface;

/* plutovg takes the nearest pixel of a texture: pictures are brought to their
 * size on the page first, by the mean of the pixels covered, or between the
 * four nearest ones */
Surface resized(const plutovg_surface_t *src, int width, int height)
{
	const int sw = plutovg_surface_get_width(src), sh = plutovg_surface_get_height(src);
	width = std::clamp(width, 1, LARGEST_PICTURE);
	height = std::clamp(height, 1, LARGEST_PICTURE);
	Surface out(plutovg_surface_create(width, height));
	if (!out || sw <= 0 || sh <= 0)
		return nullptr;

	struct Axis { int first; std::vector<float> weights; };
	auto axis = [](int from, int to) {
		std::vector<Axis> list(to);
		const double ratio = (double)from / to, reach = std::max(1.0, ratio);
		for (int i = 0; i < to; ++i)
		{
			const double centre = (i + 0.5) * ratio;
			const int a = (int)std::floor(centre - reach), b = (int)std::ceil(centre + reach);
			Axis &x = list[i];
			x.first = std::clamp(a, 0, from - 1);
			const int last = std::clamp(b, 0, from - 1);
			x.weights.assign(last - x.first + 1, 0);
			double sum = 0;
			for (int k = a; k <= b; ++k)
			{
				const double w = std::max(0.0, 1 - std::fabs(k + 0.5 - centre) / reach);
				x.weights[std::clamp(k, 0, from - 1) - x.first] += (float)w;
				sum += w;
			}
			for (float &w : x.weights)
				w /= (float)sum;
		}
		return list;
	};
	const std::vector<Axis> columns = axis(sw, width), rows = axis(sh, height);
	const unsigned char *in = plutovg_surface_get_data(src);
	unsigned char *to = plutovg_surface_get_data(out.get());
	const int inStride = plutovg_surface_get_stride(src), toStride = plutovg_surface_get_stride(out.get());
	std::vector<float> line((size_t)sw * 4);
	for (int y = 0; y < height; ++y)
	{
		std::fill(line.begin(), line.end(), 0.f);
		for (size_t k = 0; k < rows[y].weights.size(); ++k)
		{
			const float w = rows[y].weights[k];
			const unsigned char *row = in + (size_t)(rows[y].first + (int)k) * inStride;
			if (w > 0)
				for (int i = 0; i < sw * 4; ++i)
					line[i] += w * row[i];
		}
		unsigned char *d = to + (size_t)y * toStride;
		for (int x = 0; x < width; ++x, d += 4)
		{
			float sum[4] = {0, 0, 0, 0};
			const float *s = &line[(size_t)columns[x].first * 4];
			for (float w : columns[x].weights)
				for (int c = 0; c < 4; ++c)
					sum[c] += w * *s++;
			for (int c = 0; c < 4; ++c)
				d[c] = (unsigned char)std::clamp(sum[c] + 0.5f, 0.f, 255.f);
		}
	}
	return out;
}

/* a picture held in a property (base64), at its size on the page */
Surface picture(const RVNGProperty *data, const RVNGProperty *mime, double width, double height)
{
	if (!data)
		return nullptr;
	const librevenge::RVNGBinaryData bytes(data->getStr());
	const unsigned char *p = bytes.getDataBuffer();
	const int w = (int)std::lround(std::clamp(width, 1.0, (double)LARGEST_PICTURE));
	const int h = (int)std::lround(std::clamp(height, 1.0, (double)LARGEST_PICTURE));
	if (!p || !bytes.size() || bytes.size() > 0x7fffffff)
		return nullptr;
	if (is(mime, "image/svg+xml"))
	{
		const std::unique_ptr<lunasvg::Document> svg = lunasvg::Document::loadFromData((const char *)p, bytes.size());
		if (!svg)
			return nullptr;
		const lunasvg::Bitmap bitmap = svg->renderToBitmap(w, h);
		if (bitmap.isNull())
			return nullptr;
		Surface out(plutovg_surface_create(bitmap.width(), bitmap.height()));
		if (out)
			for (int y = 0; y < bitmap.height(); ++y)
				memcpy(plutovg_surface_get_data(out.get()) + (size_t)y * plutovg_surface_get_stride(out.get()),
				       bitmap.data() + (size_t)y * bitmap.stride(), (size_t)bitmap.width() * 4);
		return out;
	}
	const Surface whole(plutovg_surface_load_from_image_data(p, (int)bytes.size()));
	return whole ? resized(whole.get(), w, h) : nullptr;
}

} // namespace

void PageBox::add(double ax0, double ay0, double ax1, double ay1)
{
	if (ax0 > ax1)
		std::swap(ax0, ax1);
	if (ay0 > ay1)
		std::swap(ay0, ay1);
	if (empty())
	{
		x0 = ax0;
		y0 = ay0;
		x1 = ax1;
		y1 = ay1;
		return;
	}
	x0 = std::min(x0, ax0);
	y0 = std::min(y0, ay0);
	x1 = std::max(x1, ax1);
	y1 = std::max(y1, ay1);
}

PagePainter::PagePainter(int page)
	: m_wanted(page), m_pages(0), m_muted(0), m_surface(nullptr), m_canvas(nullptr), m_scale(1), m_originX(0), m_originY(0),
	  m_hasView(false), m_inText(false), m_faces(PAGE_FONT_COUNT, nullptr)
{
}

PagePainter::~PagePainter()
{
	for (plutovg_font_face_t *f : m_faces)
		plutovg_font_face_destroy(f);
	plutovg_canvas_destroy(m_canvas);
	plutovg_surface_destroy(m_surface);
}

double PagePainter::px(double inches) const
{
	return inches * m_scale;
}

/* (bounded: the rasterizer counts in 1/64 pixel on 32 bits) */
double PagePainter::pixelX(double inches) const
{
	return std::clamp((real(inches) - m_originX) * m_scale, -30000.0, 30000.0);
}

double PagePainter::pixelY(double inches) const
{
	return std::clamp((real(inches) - m_originY) * m_scale, -30000.0, 30000.0);
}

void PagePainter::startPage(const RVNGPropertyList &p)
{
	if (m_pages++ != m_wanted || m_canvas)
		return;
	m_page.x1 = length(p["svg:width"]);
	m_page.y1 = length(p["svg:height"]);
	const PageBox view = m_hasView ? m_view : m_page;
	if (view.empty())
		return;
	const double w = view.x1 - view.x0, h = view.y1 - view.y0, longest = std::max(w, h);
	m_scale = std::clamp(DPI * longest, LEAST, MOST) / longest;
	m_originX = view.x0;
	m_originY = view.y0;
	/* (even sizes: an odd one has no 4:2:0 form) */
	const int width = std::max(2, ((int)std::lround(w * m_scale) + 1) & ~1);
	const int height = std::max(2, ((int)std::lround(h * m_scale) + 1) & ~1);
	m_surface = plutovg_surface_create(width, height);
	if (!m_surface)
		return;
	const plutovg_color_t white = paintColour(0xffffff, 1);
	plutovg_surface_clear(m_surface, &white);
	m_canvas = plutovg_canvas_create(m_surface);
}

void PagePainter::endPage()
{
	plutovg_canvas_destroy(m_canvas);
	m_canvas = nullptr;
}

void PagePainter::setStyle(const RVNGPropertyList &p)
{
	m_style = p;
}

/* ---- paths ---- */

plutovg_path_t *PagePainter::buildPath(const RVNGPropertyListVector &list) const
{
	plutovg_path_t *path = plutovg_path_create();
	bool open = false;
	for (unsigned long i = 0; path && i < list.count(); ++i)
	{
		const RVNGPropertyList &p = list[i];
		const librevenge::RVNGString name = p["librevenge:path-action"] ? p["librevenge:path-action"]->getStr() : "L";
		const char action = name.cstr()[0];
		if (action == 'Z')
		{
			if (open)
				plutovg_path_close(path);
			continue;
		}
		float lastX = 0, lastY = 0;
		if (open)
			plutovg_path_get_current_point(path, &lastX, &lastY);
		const float x = p["svg:x"] ? (float)pixelX(length(p["svg:x"])) : lastX;
		const float y = p["svg:y"] ? (float)pixelY(length(p["svg:y"])) : lastY;
		const bool one = p["svg:x1"] && p["svg:y1"], two = p["svg:x2"] && p["svg:y2"];
		const float x1 = (float)pixelX(length(p["svg:x1"])), y1 = (float)pixelY(length(p["svg:y1"]));
		if (action == 'M' || !open)
			plutovg_path_move_to(path, x, y);
		else if (action == 'C' && one && two)
			plutovg_path_cubic_to(path, x1, y1, (float)pixelX(length(p["svg:x2"])), (float)pixelY(length(p["svg:y2"])), x, y);
		else if (action == 'Q' && one)
			plutovg_path_quad_to(path, x1, y1, x, y);
		else if (action == 'A' && p["svg:rx"] && p["svg:ry"])
			plutovg_path_arc_to(path, (float)px(length(p["svg:rx"])), (float)px(length(p["svg:ry"])), (float)(number(p["librevenge:rotate"]) * PI / 180),
			                    p["librevenge:large-arc"] ? p["librevenge:large-arc"]->getInt() != 0 : true,
			                    p["librevenge:sweep"] ? p["librevenge:sweep"]->getInt() != 0 : true, x, y);
		else
			plutovg_path_line_to(path, x, y);
		open = true;
	}
	return path;
}

void PagePainter::noteDrawn(const plutovg_path_t *path, double margin)
{
	plutovg_rect_t r;
	plutovg_path_extents(path, &r, false);
	if (!(r.w > 0 || r.h > 0))
		return;
	margin = std::max(margin, 0.5);
	m_drawn.add((r.x - margin) / m_scale + m_originX, (r.y - margin) / m_scale + m_originY,
	            (r.x + r.w + margin) / m_scale + m_originX, (r.y + r.h + margin) / m_scale + m_originY);
}

void PagePainter::paintPath(plutovg_path_t *path, bool markers)
{
	paintFill(path);
	paintStroke(path, markers);
}

bool PagePainter::readGradient(Gradient &g) const
{
	const RVNGPropertyListVector *stops = m_style.child("libcdr:gradient-stops");
	if (stops && m_style["libcdr:gradient-type"])
	{
		const librevenge::RVNGString type = m_style["libcdr:gradient-type"]->getStr();
		g.type = type == "radial" ? Gradient::Radial : type == "conical" ? Gradient::Conical : type == "square" ? Gradient::Square : Gradient::Linear;
		g.angle = number(m_style["libcdr:gradient-angle"]) * PI / 180;
		g.centreX = number(m_style["libcdr:gradient-center-x"]);
		g.centreY = number(m_style["libcdr:gradient-center-y"]);
		g.edge = number(m_style["libcdr:gradient-edge"]);
	}
	else
	{
		/* an OpenDocument gradient: its angle is the one of its bands */
		if (is(m_style["draw:style"], "radial") || is(m_style["draw:style"], "ellipsoid"))
			g.type = Gradient::Radial;
		else if (is(m_style["draw:style"], "square") || is(m_style["draw:style"], "rectangular"))
			g.type = Gradient::Square;
		g.angle = (number(m_style["draw:angle"]) - (g.type == Gradient::Linear ? 90 : 0)) * PI / 180;
		g.centreX = number(m_style["svg:cx"] ? m_style["svg:cx"] : m_style["draw:cx"], 0.5) - 0.5;
		g.centreY = 0.5 - number(m_style["svg:cy"] ? m_style["svg:cy"] : m_style["draw:cy"], 0.5);
		g.edge = number(m_style["draw:border"]) / (g.type == Gradient::Linear ? 1 : 2);
		stops = m_style.child("svg:linearGradient");
		if (!stops)
			stops = m_style.child("svg:radialGradient");
	}
	if (stops)
		for (unsigned long i = 0; i < stops->count(); ++i)
			g.stops.push_back({number((*stops)[i]["svg:offset"]), colour((*stops)[i]["svg:stop-color"])});
	else if (m_style["draw:start-color"] && m_style["draw:end-color"])
		g.stops = {{0, colour(m_style["draw:start-color"])}, {1, colour(m_style["draw:end-color"])}};
	std::stable_sort(g.stops.begin(), g.stops.end(), [](const Stop &a, const Stop &b) { return a.at < b.at; });
	return !g.stops.empty();
}

/* a fountain fill, pixel by pixel: the start colour is at the rear of a linear
 * or conical one, around a radial or square one */
void PagePainter::paintGradient(plutovg_path_t *path, const Gradient &g, double opacity)
{
	plutovg_rect_t box;
	plutovg_path_extents(path, &box, true);
	const int left = std::max(0, (int)std::floor(box.x) - 1), top = std::max(0, (int)std::floor(box.y) - 1);
	const int right = std::min(plutovg_surface_get_width(m_surface), (int)std::ceil(box.x + box.w) + 1);
	const int bottom = std::min(plutovg_surface_get_height(m_surface), (int)std::ceil(box.y + box.h) + 1);
	if (right <= left || bottom <= top)
		return;
	const Surface texture(plutovg_surface_create(right - left, bottom - top));
	if (!texture)
		return;

	uint32_t colours[1025];
	for (int i = 0; i <= 1024; ++i)
	{
		const double t = i / 1024.0;
		size_t k = 0;
		while (k + 1 < g.stops.size() && g.stops[k + 1].at <= t)
			++k;
		const Stop &a = g.stops[k], &b = g.stops[std::min(k + 1, g.stops.size() - 1)];
		const double share = b.at > a.at ? std::clamp((t - a.at) / (b.at - a.at), 0.0, 1.0) : 0;
		uint32_t c = 0xff;
		for (int s = 16; s >= 0; s -= 8)
			c = c << 8 | (uint32_t)std::lround((a.rgb >> s & 255) * (1 - share) + (b.rgb >> s & 255) * share);
		colours[i] = c;
	}

	const double ca = std::cos(g.angle), sa = std::sin(g.angle);
	const bool linear = g.type == Gradient::Linear;
	const double cx = box.x + box.w * (0.5 + (linear ? 0 : g.centreX)), cy = box.y + box.h * (0.5 - (linear ? 0 : g.centreY));
	double reach = 1;
	if (linear)
		reach = (std::fabs(box.w * ca) + std::fabs(box.h * sa)) / 2;
	else if (g.type != Gradient::Conical)
	{
		reach = 0;
		for (int k = 0; k < 4; ++k)
		{
			const double x = box.x + (k & 1 ? box.w : 0) - cx, y = cy - (box.y + (k & 2 ? box.h : 0));
			reach = std::max(reach, g.type == Gradient::Radial ? std::hypot(x, y)
			                 : std::max(std::fabs(x * ca + y * sa), std::fabs(y * ca - x * sa)));
		}
	}
	reach = std::max(reach, 1e-6);
	const double edge = std::clamp(g.edge, 0.0, 0.49), span = 1 - 2 * edge;
	const bool round = g.type == Gradient::Radial || g.type == Gradient::Square;
	unsigned char *data = plutovg_surface_get_data(texture.get());
	const int stride = plutovg_surface_get_stride(texture.get());
	for (int j = top; j < bottom; ++j)
	{
		uint32_t *row = (uint32_t *)(data + (size_t)(j - top) * stride);
		for (int i = left; i < right; ++i)
		{
			const double x = i + 0.5 - cx, y = cy - (j + 0.5);
			const double u = x * ca + y * sa, v = y * ca - x * sa;
			double t;
			switch (g.type)
			{
			case Gradient::Radial:
				t = std::hypot(x, y) / reach;
				break;
			case Gradient::Square:
				t = std::max(std::fabs(u), std::fabs(v)) / reach;
				break;
			case Gradient::Conical:
				t = 1 - std::fabs(std::atan2(v, u)) / PI;
				break;
			default:
				t = (u / reach + 1) / 2;
			}
			/* (the edge pad: shared by both ends of a linear or conical fill,
			 * all of it outside a round one) */
			t = round ? 1 - t / span : (t - edge) / span;
			row[i - left] = colours[(int)std::lround(std::clamp(t, 0.0, 1.0) * 1024)];
		}
	}
	plutovg_matrix_t place;
	plutovg_matrix_init_translate(&place, (float)left, (float)top);
	plutovg_canvas_set_texture(m_canvas, texture.get(), PLUTOVG_TEXTURE_TYPE_PLAIN, (float)opacity, &place);
	plutovg_canvas_fill_path(m_canvas, path);
}

/* a bitmap or vector pattern */
void PagePainter::paintTiles(plutovg_path_t *path, double opacity)
{
	plutovg_rect_t box;
	plutovg_path_extents(path, &box, true);
	auto side = [this](const RVNGProperty *p, double whole) {
		if (!p)
			return whole;
		return p->getUnit() == librevenge::RVNG_PERCENT ? number(p) * whole : px(length(p));
	};
	double width = side(m_style["svg:width"], box.w), height = side(m_style["svg:height"], box.h);
	width = std::fabs(width);
	height = std::fabs(height);
	if (width < 0.5 || height < 0.5)
		return;
	const Surface tile = picture(m_style["draw:fill-image"], m_style["librevenge:mime-type"], width, height);
	if (!tile)
		return;
	const bool repeat = !m_style["style:repeat"] || is(m_style["style:repeat"], "repeat");
	double x = box.x, y = box.y;
	if (is(m_style["draw:fill-image-ref-point"], "bottom-left"))
		y = box.y + box.h - height;
	x += number(m_style["draw:fill-image-ref-point-x"]) * width;
	y += number(m_style["draw:fill-image-ref-point-y"]) * height;
	plutovg_matrix_t place;
	plutovg_matrix_init_translate(&place, (float)x, (float)y);
	plutovg_matrix_scale(&place, (float)(width / plutovg_surface_get_width(tile.get())), (float)(height / plutovg_surface_get_height(tile.get())));
	plutovg_canvas_set_texture(m_canvas, tile.get(), repeat ? PLUTOVG_TEXTURE_TYPE_TILED : PLUTOVG_TEXTURE_TYPE_PLAIN, (float)opacity, &place);
	plutovg_canvas_fill_path(m_canvas, path);
}

void PagePainter::paintFill(plutovg_path_t *path)
{
	const RVNGProperty *fill = m_style["draw:fill"];
	if (!fill || is(fill, "none"))
		return;
	const double opacity = std::clamp(number(m_style["draw:opacity"], 1), 0.0, 1.0);
	plutovg_canvas_set_fill_rule(m_canvas, is(m_style["svg:fill-rule"], "evenodd") ? PLUTOVG_FILL_RULE_EVEN_ODD : PLUTOVG_FILL_RULE_NON_ZERO);
	noteDrawn(path, 0);
	Gradient gradient;
	if (is(fill, "gradient") && readGradient(gradient))
		paintGradient(path, gradient, opacity);
	else if (is(fill, "bitmap"))
		paintTiles(path, opacity);
	else if (is(fill, "solid"))
	{
		const plutovg_color_t c = paintColour(colour(m_style["draw:fill-color"]), opacity);
		plutovg_canvas_set_color(m_canvas, &c);
		plutovg_canvas_fill_path(m_canvas, path);
	}
}

void PagePainter::paintStroke(plutovg_path_t *path, bool markers)
{
	const RVNGProperty *stroke = m_style["draw:stroke"];
	if (!stroke || is(stroke, "none"))
		return;
	const double width = std::max(px(length(m_style["svg:stroke-width"])), HAIRLINE);
	const unsigned rgb = colour(m_style["svg:stroke-color"]);
	const plutovg_color_t c = paintColour(rgb, std::clamp(number(m_style["svg:stroke-opacity"], 1), 0.0, 1.0));
	const RVNGProperty *cap = m_style["svg:stroke-linecap"], *join = m_style["svg:stroke-linejoin"];
	plutovg_canvas_set_color(m_canvas, &c);
	plutovg_canvas_set_line_width(m_canvas, (float)width);
	plutovg_canvas_set_line_cap(m_canvas, is(cap, "round") ? PLUTOVG_LINE_CAP_ROUND : is(cap, "square") ? PLUTOVG_LINE_CAP_SQUARE : PLUTOVG_LINE_CAP_BUTT);
	plutovg_canvas_set_line_join(m_canvas, is(join, "round") ? PLUTOVG_LINE_JOIN_ROUND : is(join, "bevel") ? PLUTOVG_LINE_JOIN_BEVEL : PLUTOVG_LINE_JOIN_MITER);
	plutovg_canvas_set_miter_limit(m_canvas, 4);

	std::vector<float> dashes;
	if (is(stroke, "dash"))
	{
		const double gap = px(length(m_style["draw:distance"]));
		static const char *const names[2][2] = {{"draw:dots1", "draw:dots1-length"}, {"draw:dots2", "draw:dots2-length"}};
		for (const auto &n : names)
		{
			const int count = m_style[n[0]] ? std::clamp(m_style[n[0]]->getInt(), 0, 32) : 0;
			const double dot = m_style[n[1]] ? px(length(m_style[n[1]])) : width;
			for (int i = 0; i < count; ++i)
			{
				dashes.push_back((float)std::max(dot, 0.01));
				dashes.push_back((float)gap);
			}
		}
		double sum = 0;
		for (float d : dashes)
			sum += d;
		/* (finer than the pixels: drawn whole) */
		if (sum < dashes.size() * 0.5)
			dashes.clear();
	}
	plutovg_canvas_set_dash(m_canvas, 0, dashes.empty() ? nullptr : dashes.data(), (int)dashes.size());
	plutovg_canvas_stroke_path(m_canvas, path);
	plutovg_canvas_set_dash(m_canvas, 0, nullptr, 0);
	noteDrawn(path, width / 2);

	const RVNGProperty *first = m_style["libcdr:marker-start"], *last = m_style["libcdr:marker-end"];
	if (!markers || (!first && !last))
		return;
	/* the directions of the two ends, on the path made of lines */
	const Path flat(plutovg_path_clone_flatten(path));
	std::vector<plutovg_point_t> line;
	bool closed = false;
	plutovg_path_iterator_t it;
	plutovg_path_iterator_init(&it, flat.get());
	while (plutovg_path_iterator_has_next(&it))
	{
		plutovg_point_t p[3];
		const plutovg_path_command_t command = plutovg_path_iterator_next(&it, p);
		if (command == PLUTOVG_PATH_COMMAND_CLOSE)
			closed = true;
		else if (line.empty() || std::hypot(p[0].x - line.back().x, p[0].y - line.back().y) > 0.01)
			line.push_back(p[0]);
	}
	if (closed || line.size() < 2)
		return;
	const double unit = px(number(m_style["libcdr:marker-unit"]));
	if (first)
		paintMarker(first->getStr().cstr(), unit, line[0].x, line[0].y, line[0].x - line[1].x, line[0].y - line[1].y, rgb);
	const plutovg_point_t &a = line[line.size() - 2], &b = line.back();
	if (last)
		paintMarker(last->getStr().cstr(), unit, b.x, b.y, b.x - a.x, b.y - a.y, rgb);
}

/* an arrowhead: its y axis along the line, outwards */
void PagePainter::paintMarker(const char *data, double unit, double x, double y, double dx, double dy, unsigned rgb)
{
	const double l = std::hypot(dx, dy);
	const Path path(plutovg_path_create());
	if (!path || !data || l <= 0 || !plutovg_path_parse(path.get(), data, -1))
		return;
	dx /= l;
	dy /= l;
	plutovg_matrix_t m;
	plutovg_matrix_init(&m, (float)(-dy * unit), (float)(dx * unit), (float)(dx * unit), (float)(dy * unit), (float)x, (float)y);
	plutovg_path_transform(path.get(), &m);
	const plutovg_color_t c = paintColour(rgb, 1);
	plutovg_canvas_set_color(m_canvas, &c);
	plutovg_canvas_set_fill_rule(m_canvas, PLUTOVG_FILL_RULE_EVEN_ODD);
	plutovg_canvas_fill_path(m_canvas, path.get());
}

void PagePainter::drawPath(const RVNGPropertyList &p)
{
	const RVNGPropertyListVector *d = p.child("svg:d");
	if (!drawing() || !d)
		return;
	const Path path(buildPath(*d));
	if (path)
		paintPath(path.get(), true);
}

void PagePainter::drawConnector(const RVNGPropertyList &p)
{
	drawPath(p);
}

void PagePainter::drawPolygon(const RVNGPropertyList &p)
{
	const RVNGPropertyListVector *d = p.child("svg:points");
	if (!drawing() || !d)
		return;
	const Path path(buildPath(*d));
	if (!path)
		return;
	plutovg_path_close(path.get());
	paintPath(path.get(), false);
}

void PagePainter::drawPolyline(const RVNGPropertyList &p)
{
	const RVNGPropertyListVector *d = p.child("svg:points");
	if (!drawing() || !d)
		return;
	const Path path(buildPath(*d));
	if (path)
		paintStroke(path.get(), true);
}

void PagePainter::drawRectangle(const RVNGPropertyList &p)
{
	if (!drawing())
		return;
	const Path path(plutovg_path_create());
	const double w = px(length(p["svg:width"])), h = px(length(p["svg:height"]));
	const double rx = px(length(p["svg:rx"])), ry = px(length(p["svg:ry"]));
	plutovg_path_add_round_rect(path.get(), (float)pixelX(length(p["svg:x"])), (float)pixelY(length(p["svg:y"])), (float)w, (float)h, (float)rx, (float)ry);
	paintPath(path.get(), false);
}

void PagePainter::drawEllipse(const RVNGPropertyList &p)
{
	if (!drawing())
		return;
	const Path path(plutovg_path_create());
	const float cx = (float)pixelX(length(p["svg:cx"])), cy = (float)pixelY(length(p["svg:cy"]));
	plutovg_path_add_ellipse(path.get(), 0, 0, (float)px(length(p["svg:rx"])), (float)px(length(p["svg:ry"])));
	plutovg_matrix_t m;
	plutovg_matrix_init_translate(&m, cx, cy);
	plutovg_matrix_rotate(&m, (float)(number(p["librevenge:rotate"]) * PI / 180));
	plutovg_path_transform(path.get(), &m);
	paintPath(path.get(), false);
}

void PagePainter::drawGraphicObject(const RVNGPropertyList &p)
{
	if (!drawing())
		return;
	const double x = length(p["svg:x"]), y = length(p["svg:y"]), w = length(p["svg:width"]), h = length(p["svg:height"]);
	if (!(w > 0 && h > 0))
		return;
	const Surface image = picture(p["office:binary-data"], p["librevenge:mime-type"], px(w), px(h));
	if (!image)
		return;
	plutovg_canvas_save(m_canvas);
	if (const RVNGPropertyListVector *clip = p.child("libcdr:clip-path"))
	{
		const Path path(buildPath(*clip));
		plutovg_canvas_set_fill_rule(m_canvas, PLUTOVG_FILL_RULE_EVEN_ODD);
		plutovg_canvas_clip_path(m_canvas, path.get());
	}
	/* mirrored, then turned, around its middle */
	const bool flipX = p["draw:mirror-horizontal"] && p["draw:mirror-horizontal"]->getInt();
	const bool flipY = p["draw:mirror-vertical"] && p["draw:mirror-vertical"]->getInt();
	plutovg_matrix_t m;
	plutovg_matrix_init_translate(&m, (float)pixelX(x + w / 2), (float)pixelY(y + h / 2));
	plutovg_matrix_scale(&m, flipX ? -1 : 1, flipY ? -1 : 1);
	plutovg_matrix_rotate(&m, (float)(number(p["librevenge:rotate"]) * PI / 180));
	plutovg_matrix_translate(&m, (float)(-px(w) / 2), (float)(-px(h) / 2));
	const Path frame(plutovg_path_create());
	plutovg_path_add_rect(frame.get(), 0, 0, (float)px(w), (float)px(h));
	plutovg_path_transform(frame.get(), &m);
	plutovg_matrix_scale(&m, (float)(px(w) / plutovg_surface_get_width(image.get())), (float)(px(h) / plutovg_surface_get_height(image.get())));
	plutovg_canvas_set_texture(m_canvas, image.get(), PLUTOVG_TEXTURE_TYPE_PLAIN, (float)std::clamp(number(p["draw:opacity"], 1), 0.0, 1.0), &m);
	plutovg_canvas_set_fill_rule(m_canvas, PLUTOVG_FILL_RULE_NON_ZERO);
	plutovg_canvas_fill_path(m_canvas, frame.get());
	plutovg_canvas_restore(m_canvas);
	noteDrawn(frame.get(), 0);
}

/* ---- texts ---- */

namespace
{

/* the substitute of a font, by its name */
int substitute(const char *name, bool bold, bool italic)
{
	static const char *const serifs[] = {
		"times", "roman", "serif", "garam", "georgia", "dutch", "bookman", "palat", "palm", "century", "schoolbook", "caslon", "cambria", "bodoni",
		"baskerville", "goudy", "minion", "souvenir", "cooper", "korinna", "casablanca", "bernhard", "nebraska", "slab", "rockwell", "didot", "tiffany",
		/* CorelDRAW's own names for the fonts of the trade */
		"toronto", "brooklyn", "timpani", "brunswick", "gatineau", "bangkok", nullptr
	};
	static const char *const monos[] = { "courier", "mono", "consol", "typewriter", "monaco", "lucida c", "ocr", nullptr };
	std::string s(name ? name : "");
	for (char &c : s)
		if (c >= 'A' && c <= 'Z')
			c = (char)(c + 32);
	auto among = [&s](const char *const *list) {
		for (; *list; ++list)
			if (s.find(*list) != std::string::npos)
				return true;
		return false;
	};
	int face = PAGE_FONT_SANS;
	if (among(monos))
		face = PAGE_FONT_MONO;
	else if (s.find("sans") == std::string::npos && among(serifs))
		face = PAGE_FONT_SERIF;
	return face + (bold ? 1 : 0) + (italic ? 2 : 0);
}

} // namespace

plutovg_font_face_t *PagePainter::face(int index)
{
	if (!m_faces[index])
	{
		unsigned size = 0;
		const unsigned char *data = page_font_data(index, &size);
		m_faces[index] = plutovg_font_face_load_from_data(data, size, 0, nullptr, nullptr);
	}
	return m_faces[index];
}

void PagePainter::startTextObject(const RVNGPropertyList &p)
{
	m_inText = drawing();
	m_textFrame = p;
	m_paragraphs.clear();
	m_spans.clear();
}

void PagePainter::openParagraph(const RVNGPropertyList &p)
{
	if (!m_inText)
		return;
	m_paragraphs.emplace_back();
	Paragraph &q = m_paragraphs.back();
	const RVNGProperty *align = p["fo:text-align"];
	if (is(align, "center"))
		q.align = Paragraph::Centre;
	else if (is(align, "end") || is(align, "right"))
		q.align = Paragraph::Right;
	else if (is(align, "justify"))
		q.align = Paragraph::Justify;
	else if (is(align, "full"))
		q.align = Paragraph::Full;
	auto read = [](const RVNGProperty *v, double &value, bool &isPoints) {
		if (!v)
			return;
		isPoints = v->getUnit() != librevenge::RVNG_PERCENT && v->getUnit() != librevenge::RVNG_GENERIC;
		value = isPoints ? points(v, 0) : number(v);
	};
	read(p["fo:line-height"], q.lineHeight, q.linePoints);
	read(p["fo:margin-top"], q.before, q.beforePoints);
	read(p["fo:margin-bottom"], q.after, q.afterPoints);
}

void PagePainter::openSpan(const RVNGPropertyList &p)
{
	if (!m_inText)
		return;
	Span s;
	const librevenge::RVNGString name = p["style:font-name"] ? p["style:font-name"]->getStr() : "";
	s.face = substitute(name.cstr(), is(p["fo:font-weight"], "bold"), is(p["fo:font-style"], "italic") || is(p["fo:font-style"], "oblique"));
	s.size = std::clamp(points(p["fo:font-size"], 12), 0.1, 10000.0);
	s.scaleX = number(p["style:text-scale"], 1);
	if (!(s.scaleX > 0))
		s.scaleX = 1;
	s.shiftX = number(p["libcdr:shift-x"]);
	s.shiftY = number(p["libcdr:shift-y"]);
	s.turn = number(p["libcdr:rotate"]) * PI / 180;
	s.letters = number(p["libcdr:letter-spacing"]);
	s.words = number(p["libcdr:word-spacing"], 1);
	s.fill = !is(p["draw:fill"], "none");
	s.colour = colour(p["fo:color"]);
	s.stroke = p["draw:stroke"] && !is(p["draw:stroke"], "none");
	s.strokeColour = colour(p["svg:stroke-color"]);
	s.strokeWidth = length(p["svg:stroke-width"]);
	m_spans.push_back(s);
	if (m_paragraphs.empty())
		m_paragraphs.emplace_back();
	if (m_paragraphs.back().firstSpan < 0)
		m_paragraphs.back().firstSpan = (int)m_spans.size() - 1;
}

double PagePainter::advance(const Span &s, unsigned code)
{
	plutovg_font_face_t *f = face(s.face);
	const double size = s.size / 72 * m_scale * s.scaleX;
	if (!f)
		return 0;
	float space = 0, width = 0;
	plutovg_font_face_get_glyph_metrics(f, (float)size, ' ', &space, nullptr, nullptr);
	if (code == '\t')
		return 4 * space;
	plutovg_font_face_get_glyph_metrics(f, (float)size, code, &width, nullptr, nullptr);
	return (code == ' ' || code == 0xa0 ? width * s.words : width) + s.letters * space;
}

void PagePainter::addText(const char *utf8)
{
	if (!m_inText || !utf8)
		return;
	if (m_spans.empty())
		m_spans.emplace_back();
	if (m_paragraphs.empty())
		m_paragraphs.emplace_back();
	plutovg_text_iterator_t it;
	plutovg_text_iterator_init(&it, utf8, -1, PLUTOVG_TEXT_ENCODING_UTF8);
	while (plutovg_text_iterator_has_next(&it))
	{
		const unsigned code = plutovg_text_iterator_next(&it);
		/* (soft hyphens and marks of direction have no shape) */
		if (code == 0xad || (code >= 0x200b && code <= 0x200f) || code == 0xfeff || (code < 32 && code != '\n' && code != '\t'))
			continue;
		const double width = code == '\n' ? 0 : advance(m_spans.back(), code);
		m_paragraphs.back().glyphs.push_back({code, (int)m_spans.size() - 1, width});
	}
}

void PagePainter::insertText(const librevenge::RVNGString &text)
{
	addText(text.cstr());
}

void PagePainter::insertTab()
{
	addText("\t");
}

void PagePainter::insertSpace()
{
	addText(" ");
}

void PagePainter::insertLineBreak()
{
	addText("\n");
}

/* the distance between two base lines, in pixels: a share of the height of the
 * characters, from their top to their foot, or a length */
double PagePainter::lineHeight(const Paragraph &p, const Span &s)
{
	if (p.linePoints)
		return p.lineHeight / 72 * m_scale;
	float ascent = 0, descent = 0;
	plutovg_font_face_get_metrics(face(s.face), (float)(s.size / 72 * m_scale), &ascent, &descent, nullptr, nullptr);
	return p.lineHeight * (ascent - descent);
}

void PagePainter::paintLine(const Paragraph &p, size_t from, size_t to, double x, double y, double width, bool last, const plutovg_matrix_t &turn)
{
	while (to > from && p.glyphs[to - 1].code == ' ')
		--to;
	double used = 0;
	size_t spaces = 0;
	for (size_t i = from; i < to; ++i)
	{
		used += p.glyphs[i].advance;
		spaces += p.glyphs[i].code == ' ';
	}
	double gap = 0;
	if (p.align == Paragraph::Centre)
		x += (width - used) / 2;
	else if (p.align == Paragraph::Right)
		x += width - used;
	else if (width > 0 && spaces && used < width && (p.align == Paragraph::Full || (p.align == Paragraph::Justify && !last)))
		gap = (width - used) / spaces;

	/* a text has one drawing order: each character's fill, then its outline */
	for (size_t i = from; i < to; ++i)
	{
		const Glyph &g = p.glyphs[i];
		const Span &s = m_spans[g.span];
		const double size = s.size / 72 * m_scale;
		plutovg_font_face_t *f = face(s.face);
		if (f && g.code != ' ' && g.code != '\t')
		{
			const Path path(plutovg_path_create());
			plutovg_font_face_get_glyph_path(f, (float)size, 0, 0, g.code, path.get());
			plutovg_matrix_t m = turn;
			plutovg_matrix_translate(&m, (float)(x + s.shiftX * size * s.scaleX), (float)(y - s.shiftY * size));
			plutovg_matrix_rotate(&m, (float)-s.turn);
			plutovg_matrix_scale(&m, (float)s.scaleX, 1);
			plutovg_path_transform(path.get(), &m);
			plutovg_canvas_set_fill_rule(m_canvas, PLUTOVG_FILL_RULE_NON_ZERO);
			if (s.fill)
			{
				const plutovg_color_t c = paintColour(s.colour, 1);
				plutovg_canvas_set_color(m_canvas, &c);
				plutovg_canvas_fill_path(m_canvas, path.get());
			}
			/* (an outline thinner than a pixel is not brought to one: it would
			 * embolden small characters) */
			if (s.stroke && px(s.strokeWidth) > 0.05)
			{
				const plutovg_color_t c = paintColour(s.strokeColour, 1);
				plutovg_canvas_set_color(m_canvas, &c);
				plutovg_canvas_set_dash(m_canvas, 0, nullptr, 0);
				plutovg_canvas_set_line_width(m_canvas, (float)px(s.strokeWidth));
				plutovg_canvas_set_line_join(m_canvas, PLUTOVG_LINE_JOIN_MITER);
				plutovg_canvas_set_miter_limit(m_canvas, 4);
				plutovg_canvas_stroke_path(m_canvas, path.get());
			}
			noteDrawn(path.get(), 0);
		}
		x += g.advance + (g.code == ' ' ? gap : 0);
	}
}

void PagePainter::endTextObject()
{
	if (!m_inText)
		return;
	m_inText = false;
	if (m_spans.empty())
		return;
	const RVNGPropertyList &f = m_textFrame;
	const double w = px(length(f["svg:width"])), h = px(length(f["svg:height"]));
	const double left = pixelX(length(f["svg:x"])), top = pixelY(length(f["svg:y"]));
	/* a frame, or only the start of a first base line */
	const bool framed = w > 0 && h > 0;
	plutovg_matrix_t turn;
	plutovg_matrix_init_identity(&turn);
	if (const double angle = number(f["librevenge:rotate"]))
	{
		plutovg_matrix_translate(&turn, (float)(left + w / 2), (float)(top + h / 2));
		plutovg_matrix_rotate(&turn, (float)(angle * PI / 180));
		plutovg_matrix_translate(&turn, (float)(-left - w / 2), (float)(-top - h / 2));
	}
	double y = top;
	bool first = true;
	for (const Paragraph &p : m_paragraphs)
	{
		const std::vector<Glyph> &g = p.glyphs;
		const Span &own = m_spans[g.empty() ? std::max(p.firstSpan, 0) : g[0].span];
		float ascent = 0, descent = 0;
		plutovg_font_face_get_metrics(face(own.face), (float)(own.size / 72 * m_scale), &ascent, &descent, nullptr, nullptr);
		if (!first && framed)
			y += p.beforePoints ? p.before / 72 * m_scale : std::max(0.0, p.before - 1) * (ascent - descent);
		size_t from = 0;
		do
		{
			/* where the line ends: at a break, or at the last space that fits */
			size_t to = from, next, space = 0;
			double used = 0;
			bool broken = false;
			for (; to < g.size() && g[to].code != '\n'; ++to)
			{
				used += g[to].advance;
				if (g[to].code == ' ')
					space = to + 1;
				else if (framed && used > w * 1.001 && to > from)
				{
					if (space > from)
						to = space;
					broken = true;
					break;
				}
			}
			next = broken ? to : to + 1;
			const Span *tallest = &own;
			for (size_t i = from; i < to; ++i)
				if (m_spans[g[i].span].size > tallest->size || i == from)
					tallest = &m_spans[g[i].span];
			if (first && framed)
			{
				float up = 0;
				plutovg_font_face_get_metrics(face(tallest->face), (float)(tallest->size / 72 * m_scale), &up, nullptr, nullptr, nullptr);
				y += up;
			}
			else if (!first)
				y += lineHeight(p, *tallest);
			first = false;
			paintLine(p, from, to, left, y, w, !broken, turn);
			from = next;
		} while (from < g.size());
		if (framed)
			y += p.afterPoints ? p.after / 72 * m_scale : p.after * (ascent - descent);
	}
	m_paragraphs.clear();
	m_spans.clear();
}
