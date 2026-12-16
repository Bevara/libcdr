/*
 *  Draws what a librevenge import library (libcdr...) describes on a bitmap.
 *
 *  librevenge's libraries read a document and call a drawing interface: styles,
 *  paths, pictures, texts. This is such an interface, over plutovg, for one page.
 *  It also follows the properties that libcdr adds (libcdr:*) where the
 *  OpenDocument ones cannot say what CorelDRAW draws.
 *
 *  This file is part of the Bevara filters, LGPL-2.1-or-later.
 */
#ifndef PAGE_PAINTER_H
#define PAGE_PAINTER_H

#include <string>
#include <vector>

#include <librevenge/librevenge.h>
#include <plutovg.h>

struct PageBox
{
	double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	bool empty() const { return !(x1 > x0 && y1 > y0); }
	void add(double ax0, double ay0, double ax1, double ay1);
	bool meets(const PageBox &o) const { return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1; }
};

class PagePainter : public librevenge::RVNGDrawingInterface
{
public:
	explicit PagePainter(int page);
	~PagePainter() override;
	PagePainter(const PagePainter &) = delete;
	PagePainter &operator=(const PagePainter &) = delete;

	/* draws this part of the plane (inches) in place of the page */
	void setView(const PageBox &view) { m_view = view; m_hasView = true; }

	const plutovg_surface_t *surface() const { return m_surface; }
	int pages() const { return m_pages; }
	/* of the page, and of all that was drawn, in inches */
	const PageBox &pageBox() const { return m_page; }
	const PageBox &drawnBox() const { return m_drawn; }

	void startDocument(const librevenge::RVNGPropertyList &) override {}
	void endDocument() override {}
	void setDocumentMetaData(const librevenge::RVNGPropertyList &) override {}
	void defineEmbeddedFont(const librevenge::RVNGPropertyList &) override {}
	void startPage(const librevenge::RVNGPropertyList &) override;
	void endPage() override;
	void startMasterPage(const librevenge::RVNGPropertyList &) override { ++m_muted; }
	void endMasterPage() override { --m_muted; }
	void setStyle(const librevenge::RVNGPropertyList &) override;
	void startLayer(const librevenge::RVNGPropertyList &) override {}
	void endLayer() override {}
	void startEmbeddedGraphics(const librevenge::RVNGPropertyList &) override {}
	void endEmbeddedGraphics() override {}
	void openGroup(const librevenge::RVNGPropertyList &) override {}
	void closeGroup() override {}
	void drawRectangle(const librevenge::RVNGPropertyList &) override;
	void drawEllipse(const librevenge::RVNGPropertyList &) override;
	void drawPolygon(const librevenge::RVNGPropertyList &) override;
	void drawPolyline(const librevenge::RVNGPropertyList &) override;
	void drawPath(const librevenge::RVNGPropertyList &) override;
	void drawGraphicObject(const librevenge::RVNGPropertyList &) override;
	void drawConnector(const librevenge::RVNGPropertyList &) override;
	void startTextObject(const librevenge::RVNGPropertyList &) override;
	void endTextObject() override;
	void startTableObject(const librevenge::RVNGPropertyList &) override { ++m_muted; }
	void openTableRow(const librevenge::RVNGPropertyList &) override {}
	void closeTableRow() override {}
	void openTableCell(const librevenge::RVNGPropertyList &) override {}
	void closeTableCell() override {}
	void insertCoveredTableCell(const librevenge::RVNGPropertyList &) override {}
	void endTableObject() override { --m_muted; }
	void insertTab() override;
	void insertSpace() override;
	void insertText(const librevenge::RVNGString &) override;
	void insertLineBreak() override;
	void insertField(const librevenge::RVNGPropertyList &) override {}
	void openOrderedListLevel(const librevenge::RVNGPropertyList &) override {}
	void openUnorderedListLevel(const librevenge::RVNGPropertyList &) override {}
	void closeOrderedListLevel() override {}
	void closeUnorderedListLevel() override {}
	void openListElement(const librevenge::RVNGPropertyList &p) override { openParagraph(p); }
	void closeListElement() override {}
	void defineParagraphStyle(const librevenge::RVNGPropertyList &) override {}
	void openParagraph(const librevenge::RVNGPropertyList &) override;
	void closeParagraph() override {}
	void defineCharacterStyle(const librevenge::RVNGPropertyList &) override {}
	void openSpan(const librevenge::RVNGPropertyList &) override;
	void closeSpan() override {}
	void openLink(const librevenge::RVNGPropertyList &) override {}
	void closeLink() override {}

private:
	struct Stop { double at; unsigned rgb; };
	struct Gradient
	{
		enum Type { Linear, Radial, Conical, Square } type = Linear;
		double angle = 0, centreX = 0, centreY = 0, edge = 0;
		std::vector<Stop> stops;
	};
	struct Span
	{
		int face = 0;
		double size = 12, scaleX = 1;          /* points, share */
		double shiftX = 0, shiftY = 0;         /* em, up positive */
		double turn = 0;                       /* radians, counter-clockwise */
		double letters = 0, words = 1;         /* shares of a space */
		bool fill = true, stroke = false;
		unsigned colour = 0, strokeColour = 0;
		double strokeWidth = 0;                /* inches */
	};
	struct Glyph { unsigned code; int span; double advance; };
	struct Paragraph
	{
		enum Align { Left, Centre, Right, Justify, Full } align = Left;
		double lineHeight = 1, before = 0, after = 0;
		bool linePoints = false, beforePoints = false, afterPoints = false;
		std::vector<Glyph> glyphs;
		int firstSpan = -1;
	};

	bool drawing() const { return m_canvas && !m_muted; }
	double px(double inches) const;
	double pixelX(double inches) const;
	double pixelY(double inches) const;
	plutovg_path_t *buildPath(const librevenge::RVNGPropertyListVector &) const;
	void paintPath(plutovg_path_t *path, bool markers);
	void paintFill(plutovg_path_t *path);
	void paintStroke(plutovg_path_t *path, bool markers);
	void paintMarker(const char *data, double unit, double x, double y, double dx, double dy, unsigned colour);
	void paintGradient(plutovg_path_t *path, const Gradient &gradient, double opacity);
	void paintTiles(plutovg_path_t *path, double opacity);
	bool readGradient(Gradient &gradient) const;
	void noteDrawn(const plutovg_path_t *path, double margin);

	void addText(const char *utf8);
	plutovg_font_face_t *face(int index);
	double advance(const Span &span, unsigned code);
	double lineHeight(const Paragraph &paragraph, const Span &span);
	void paintLine(const Paragraph &paragraph, size_t from, size_t to, double x, double y, double width, bool last, const plutovg_matrix_t &turn);

	int m_wanted, m_pages, m_muted;
	plutovg_surface_t *m_surface;
	plutovg_canvas_t *m_canvas;
	double m_scale, m_originX, m_originY;
	PageBox m_page, m_view, m_drawn;
	bool m_hasView;
	librevenge::RVNGPropertyList m_style;

	bool m_inText;
	librevenge::RVNGPropertyList m_textFrame;
	std::vector<Paragraph> m_paragraphs;
	std::vector<Span> m_spans;
	std::vector<plutovg_font_face_t *> m_faces;
};

#endif
