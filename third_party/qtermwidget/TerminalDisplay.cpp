/*
    This file is part of Konsole, a terminal emulator for KDE.

    Copyright 2006-2008 by Robert Knight <robertknight@gmail.com>
    Copyright 1997,1998 by Lars Doelle <lars.doelle@on-line.de>

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
    02110-1301  USA.
*/

// Own
#include "TerminalDisplay.h"

// Qt
#include <QAbstractButton>
#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QKeyEvent>
#include <QEvent>
#include <QTime>
#include <QFile>
#include <QGridLayout>
#include <QLabel>
#include <QLayout>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QToolTip>
#include <QRegularExpression>
#include <QStyle>
#include <QVarLengthArray>
#include <QtMath>
#include <QTimer>
#include <QtDebug>
#include <QUrl>
#include <QMimeData>
#include <QDrag>

// KDE
//#include <kshell.h>
//#include <KColorScheme>
//#include <KCursor>
//#include <kdebug.h>
//#include <KLocale>
//#include <KMenu>
//#include <KNotification>
//#include <KGlobalSettings>
//#include <KShortcut>
//#include <KIO/NetAccess>

// Konsole
//#include <config-apps.h>
#include "Filter.h"
#include "konsole_wcwidth.h"
#include "Screen.h"
#include "ScreenWindow.h"
#include "TerminalCharacterDecoder.h"

using namespace Konsole;
using namespace Qt::Literals::StringLiterals;

#define yMouseScroll 1

#define REPCHAR   "ABCDEFGHIJKLMNOPQRSTUVWXYZ" \
                  "abcdefgjijklmnopqrstuvwxyz" \
                  "0123456789./+@"

const ColorEntry Konsole::base_color_table[TABLE_COLORS] =
// The following are almost IBM standard color codes, with some slight
// gamma correction for the dim colors to compensate for bright X screens.
// It contains the 8 ansiterm/xterm colors in 2 intensities.
{
  // Fixme: could add faint colors here, also.
  // normal
  ColorEntry(QColor(0x00,0x00,0x00), false), ColorEntry( QColor(0xB2,0xB2,0xB2), true), // Dfore, Dback
  ColorEntry(QColor(0x00,0x00,0x00), false), ColorEntry( QColor(0xB2,0x18,0x18), false), // Black, Red
  ColorEntry(QColor(0x18,0xB2,0x18), false), ColorEntry( QColor(0xB2,0x68,0x18), false), // Green, Yellow
  ColorEntry(QColor(0x18,0x18,0xB2), false), ColorEntry( QColor(0xB2,0x18,0xB2), false), // Blue, Magenta
  ColorEntry(QColor(0x18,0xB2,0xB2), false), ColorEntry( QColor(0xB2,0xB2,0xB2), false), // Cyan, White
  // intensiv
  ColorEntry(QColor(0x00,0x00,0x00), false), ColorEntry( QColor(0xFF,0xFF,0xFF), true),
  ColorEntry(QColor(0x68,0x68,0x68), false), ColorEntry( QColor(0xFF,0x54,0x54), false),
  ColorEntry(QColor(0x54,0xFF,0x54), false), ColorEntry( QColor(0xFF,0xFF,0x54), false),
  ColorEntry(QColor(0x54,0x54,0xFF), false), ColorEntry( QColor(0xFF,0x54,0xFF), false),
  ColorEntry(QColor(0x54,0xFF,0xFF), false), ColorEntry( QColor(0xFF,0xFF,0xFF), false)
};

// scroll increment used when dragging selection at top/bottom of window.

// static
bool TerminalDisplay::_antialiasText = true;
bool TerminalDisplay::HAVE_TRANSPARENCY = true;

// we use this to force QPainter to display text in LTR mode
// more information can be found in: http://unicode.org/reports/tr9/
const QChar LTR_OVERRIDE_CHAR( 0x202D );

inline int TerminalDisplay::loc(int x, int y) const
{
    // if (y < 0 || y >= _lines) {
    //     qWarning() << "loc(): Y:" << y << ", Lines:" << _lines;
    // }
    // if (x < 0 || x >= _columns) {
    //     qWarning() << "loc(): X:" << x << ", Columns:" << _columns;
    // }

    // Q_ASSERT(y >= 0 && y < _lines);
    // Q_ASSERT(x >= 0 && x < _columns);

    x = qBound(0, x, _columns - 1);
    y = qBound(0, y, _lines - 1);

    return y * _columns + x;
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                                Colors                                     */
/*                                                                           */
/* ------------------------------------------------------------------------- */

/* Note that we use ANSI color order (bgr), while IBMPC color order is (rgb)

   Code        0       1       2       3       4       5       6       7
   ----------- ------- ------- ------- ------- ------- ------- ------- -------
   ANSI  (bgr) Black   Red     Green   Yellow  Blue    Magenta Cyan    White
   IBMPC (rgb) Black   Blue    Green   Cyan    Red     Magenta Yellow  White
*/


// using global statics for the unclutter feature makes tracking the override cursor simple
// there's only one cursor to override and only one terminal relevant for that at any time
// gs_deadSpot serves as flag and also allows a position check - it doesn't matter that this isn't
// correct when checking the position across instances as its only purpose is to catch judder when
// the user doesn't really touch the mouse - once the mouse moves we'll quickly be out of the deadzone
static QPoint gs_deadSpot(-1,-1);
static QPoint gs_futureDeadSpot;
std::shared_ptr<QTimer> TerminalDisplay::_hideMouseTimer;

// Share the smae background pixmap across mutliple tabs, windows, …
typedef QPair<QPixmap,QList<void*>> SharedPixmap;
class ScaledPixmapCache : public QMap<QString,SharedPixmap>
{
    public:
        bool attach(void *hook, QString imageFile)
        {
            if (imageFile.isEmpty())
                return false;
            ScaledPixmapCache::iterator it = find(imageFile);
            if (it == end())
            {
                QPixmap pix;
                if (!pix.load(imageFile))
                    return false; // bogus image path, stupid user
                it = insert(imageFile, SharedPixmap(pix, QList<void*>() << hook));
                return true;
            }
            if (!it->second.contains(hook))
                it->second << hook;
            return true;
        }
        bool detach(void *hook, QString imageFile)
        {
            ScaledPixmapCache::iterator it = find(imageFile);
            if (it == end() || !it->second.contains(hook))
                return false;
            it->second.removeAll(hook);
            if (it->second.isEmpty())
                erase(it);
            return true;
        }
        void detach(void *hook)
        {
            ScaledPixmapCache::iterator it = begin();
            while (it != end())
            {
                it->second.removeAll(hook);
                if (it->second.isEmpty())
                    it = erase(it);
                else
                    ++it;
            }
        }
        QPixmap pixmap(QString imageFile)
        {
            ScaledPixmapCache::const_iterator it = constFind(imageFile);
            return it == constEnd() ? QPixmap() : it->first;
        }
};
static ScaledPixmapCache gs_backgroundCache;

ScreenWindow* TerminalDisplay::screenWindow() const
{
    return _screenWindow;
}
void TerminalDisplay::setScreenWindow(ScreenWindow* window)
{
    // disconnect existing screen window if any
    if ( _screenWindow )
    {
        disconnect( _screenWindow , nullptr , this , nullptr );
    }

    _screenWindow = window;

    if ( window )
    {

// TODO: Determine if this is an issue.
//#warning "The order here is not specified - does it matter whether updateImage or updateLineProperties comes first?"
        connect( _screenWindow , SIGNAL(outputChanged()) , this , SLOT(updateLineProperties()) );
        connect( _screenWindow , SIGNAL(outputChanged()) , this , SLOT(updateImage()) );
        connect( _screenWindow , SIGNAL(outputChanged()) , this , SLOT(updateFilters()) );
        connect( _screenWindow , SIGNAL(scrolled(int)) , this , SLOT(updateFilters()) );
        connect( _screenWindow , &ScreenWindow::scrollToEnd , this , &TerminalDisplay::scrollToEnd );
        window->setWindowLines(_lines);
    }
}

const ColorEntry* TerminalDisplay::colorTable() const
{
  return _colorTable;
}
void TerminalDisplay::setBackgroundColor(const QColor& color)
{
    _colorTable[DEFAULT_BACK_COLOR].color = color;
    QPalette p = palette();
      p.setColor( backgroundRole(), color );
      setPalette( p );

      // Avoid propagating the palette change to the scroll bar
      _scrollBar->setPalette( QApplication::palette() );

    update();
}
void TerminalDisplay::setForegroundColor(const QColor& color)
{
    _colorTable[DEFAULT_FORE_COLOR].color = color;

    update();
}
void TerminalDisplay::setColorTable(const ColorEntry table[])
{
  for (int i = 0; i < TABLE_COLORS; i++)
      _colorTable[i] = table[i];

  setBackgroundColor(_colorTable[DEFAULT_BACK_COLOR].color);
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                                   Font                                    */
/*                                                                           */
/* ------------------------------------------------------------------------- */

/*
   The VT100 has 32 special graphical characters. The usual vt100 extended
   xterm fonts have these at 0x00..0x1f.

   QT's iso mapping leaves 0x00..0x7f without any changes. But the graphicals
   come in here as proper unicode characters.

   We treat non-iso10646 fonts as VT100 extended and do the required mapping
   from unicode to 0x00..0x1f. The remaining translation is then left to the
   QCodec.
*/

bool TerminalDisplay::isLineChar(Character c) const {
    return _drawLineChars && c.isLineChar();
}

bool TerminalDisplay::isLineCharString(const std::u32string& string) const {
    return string.length() > 0 && _drawLineChars && string[0] >= 0x2500 && string[0] <= 0x259F;
}


// assert for i in [0..31] : vt100extended(vt100_graphics[i]) == i.

unsigned short Konsole::vt100_graphics[32] =
{ // 0/8     1/9    2/10    3/11    4/12    5/13    6/14    7/15
  0x0020, 0x25C6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0x00b0,
  0x00b1, 0x2424, 0x240b, 0x2518, 0x2510, 0x250c, 0x2514, 0x253c,
  0xF800, 0xF801, 0x2500, 0xF803, 0xF804, 0x251c, 0x2524, 0x2534,
  0x252c, 0x2502, 0x2264, 0x2265, 0x03C0, 0x2260, 0x00A3, 0x00b7
};

void TerminalDisplay::fontChange(const QFont&)
{
  // Fractional metrics: at scale factors like 125% the real advance of a
  // character is rarely a whole number of pixels. The cell is a whole number
  // (the rounded advance); text is placed on that grid glyph by glyph (see
  // drawGridText()), so it does not matter that the two differ slightly.
  const QFontMetricsF fm(font());
  const int repLength = static_cast<int>(qstrlen(REPCHAR));
  const qreal repWidth = fm.horizontalAdvance(QLatin1String(REPCHAR));

  _fontHeight = qMax(1, qCeil(fm.ascent() + fm.descent() - 0.01)) + static_cast<int>(_lineSpacing);

  // waba TerminalDisplay 1.123:
  // "Base character width on widest ASCII character. This prevents too wide
  //  characters in the presence of double wide (e.g. Japanese) characters."
  // Get the width from representative normal width characters
  _fontWidth = qMax(1, qRound(repWidth / repLength));

  _fontAscent = qRound(fm.ascent());

  // The real advance of a character is rarely exactly the cell width (7.98
  // pixels in a cell of 8, say). Text is drawn with the difference as letter
  // spacing, which makes every character advance by exactly one cell. Letter
  // spacing switches ligatures off, though: when those are wanted, text is
  // drawn without it, in pieces short enough not to drift by half a pixel.
  _charAdvance = repWidth / repLength;
  const qreal difference = _fontWidth - _charAdvance;
  _letterSpacing = 0;
  _pieceLimit = 100000;
  if (qAbs(difference) > 0.001)
  {
      if (_ligatures)
          _pieceLimit = qMax(1, static_cast<int>(0.5 / qAbs(difference)));
      else
          _letterSpacing = difference;
  }
  _plainChars.clear();

  // A bold face that is wider than the regular one (typically a bold that the
  // system synthesizes, for a family that has none) does not fit the cells:
  // such a font shows "bold" text with the intense colour only.
  QFont bold(font());
  bold.setBold(true);
  const qreal boldWidth = QFontMetricsF(bold).horizontalAdvance(QLatin1String(REPCHAR));
  _boldFits = font().bold() || qAbs(boldWidth - repWidth) / repLength < 0.1;

  emit changedFontMetricSignal( _fontHeight, _fontWidth );
  propagateSize();

  // We will run paint event testing procedure.
  // Although this operation will destroy the original content,
  // the content will be drawn again after the test.
  _drawTextTestFlag = true;
  update();
}

void TerminalDisplay::calDrawTextAdditionHeight(QPainter& painter)
{
    QRect test_rect, feedback_rect;
    test_rect.setRect(1, 1, _fontWidth * 4, _fontHeight);
    painter.save();
    painter.setOpacity(0);
    painter.drawText(test_rect, Qt::AlignBottom, LTR_OVERRIDE_CHAR + QLatin1String("Mq"), &feedback_rect);
    painter.restore();

    _drawTextAdditionHeight = qMax(0, (feedback_rect.height() - _fontHeight) / 2);

    _drawTextTestFlag = false;
}

void TerminalDisplay::setVTFont(const QFont& f)
{
  QFont font = f;

  // Check if font is not fixed pitch and print a warning
  if ( !QFontInfo(font).fixedPitch() )
  {
      qDebug() << "Using a variable-width font in the terminal.  This may cause performance degradation and display/alignment errors.";
  }

  // hint that text should be drawn without anti-aliasing.
  // depending on the user's font configuration, this may not be respected
  if (!_antialiasText)
      font.setStyleStrategy( QFont::NoAntialias );

  // experimental optimization.  Konsole assumes that the terminal is using a
  // mono-spaced font, in which case kerning information should have no effect.
  // Disabling kerning saves some computation when rendering text.
  font.setKerning(false);

  // QFont::ForceIntegerMetrics has been removed.
  // Set full hinting instead to ensure the letters are aligned properly.
  font.setHintingPreference(QFont::PreferFullHinting);

  // "Draw intense colors in bold font" feature needs to use different font weights. StyleName
  // property, when set, doesn't allow weight changes. Since all properties (weight, stretch,
  // italic, etc) are stored in QFont independently, in almost all cases styleName is not needed.
  font.setStyleName(QString());

  // Programming ligatures ("->" drawn as an arrow, "!=" as a crossed equals
  // sign...) join characters that a terminal keeps in separate cells, and
  // change under the cursor while typing: off unless asked for.
  font.clearFeatures();
  if (!_ligatures)
  {
      for (const char* tag : {"liga", "clig", "calt", "dlig"})
          font.setFeature(*QFont::Tag::fromString(tag), 0);
  }

  QWidget::setFont(font);
  fontChange(font);
}

void TerminalDisplay::setLigatures(bool enabled)
{
  if (_ligatures == enabled)
      return;
  _ligatures = enabled;
  setVTFont(font());
}

void TerminalDisplay::setFont(const QFont &)
{
  // ignore font change request if not coming from konsole itself
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                         Constructor / Destructor                          */
/*                                                                           */
/* ------------------------------------------------------------------------- */

TerminalDisplay::TerminalDisplay(QWidget *parent)
:QWidget(parent)
,_screenWindow(nullptr)
,_allowBell(true)
,_gridLayout(nullptr)
,_fontHeight(1)
,_fontWidth(1)
,_fontAscent(1)
,_boldIntense(true)
,_boldFits(true)
,_ligatures(false)
,_charAdvance(1)
,_letterSpacing(0)
,_pieceLimit(100000)
,_lines(1)
,_columns(1)
,_usedLines(1)
,_usedColumns(1)
,_contentHeight(1)
,_contentWidth(1)
,_image(nullptr)
,_randomSeed(0)
,_resizing(false)
,_terminalSizeHint(false)
,_terminalSizeStartup(true)
,_bidiEnabled(true)
,_mouseMarks(false)
,_disabledBracketedPasteMode(false)
,_actSel(0)
,_wordSelectionMode(false)
,_lineSelectionMode(false)
,_preserveLineBreaks(false)
,_columnSelectionMode(false)
,_scrollbarLocation(QTermWidget::NoScrollBar)
,_wordCharacters(QLatin1String(":@-./_~"))
,_bellMode(SystemBeepBell)
,_blinking(false)
,_hasBlinker(false)
,_cursorBlinking(false)
,_hasBlinkingCursor(false)
,_allowBlinkingText(true)
,_ctrlDrag(false)
,_tripleClickMode(SelectWholeLine)
,_isFixedSize(false)
,_possibleTripleClick(false)
,_resizeWidget(nullptr)
,_resizeTimer(nullptr)
,_flowControlWarningEnabled(false)
,_outputSuspendedLabel(nullptr)
,_lineSpacing(0)
,_colorsInverted(false)
,_opacity(static_cast<qreal>(1))
,_backgroundMode(None)
,_filterChain(new TerminalImageFilterChain())
,_cursorShape(Emulation::KeyboardCursorShape::BlockCursor)
,mMotionAfterPasting(NoMoveScreenWindow)
,_confirmMultilinePaste(true)
,_trimPastedTrailingNewlines(false)
,_linkTooltipsEnabled(true)
,_linkTooltipTimer(nullptr)
,_leftBaseMargin(1)
,_topBaseMargin(1)
,_drawLineChars(true)
,_mouseAutohideDelay(-1)
{
  // variables for draw text
  _drawTextAdditionHeight = 0;
  _drawTextTestFlag = false;

  // terminal applications are not designed with Right-To-Left in mind,
  // so the layout is forced to Left-To-Right
  setLayoutDirection(Qt::LeftToRight);

  // The offsets are not yet calculated.
  // Do not calculate these too often to be more smoothly when resizing
  // konsole in opaque mode.
  _topMargin = _topBaseMargin;
  _leftMargin = _leftBaseMargin;

  // create scroll bar for scrolling output up and down
  // set the scroll bar's slider to occupy the whole area of the scroll bar initially
  _scrollBar = new ScrollBar(this);
  // since the contrast with the terminal background may not be enough,
  // the scrollbar should be auto-filled if not transient
  if (!_scrollBar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, _scrollBar))
    _scrollBar->setAutoFillBackground(true);
  setScroll(0,0);
  _scrollBar->setCursor( Qt::ArrowCursor );
  connect(_scrollBar, SIGNAL(valueChanged(int)), this,
                        SLOT(scrollBarPositionChanged(int)));
  // qtermwidget: we have to hide it here due the _scrollbarLocation==NoScrollBar
  // check in TerminalDisplay::setScrollBarPosition(ScrollBarPosition position)
  _scrollBar->hide();

  // setup timers for blinking cursor and text
  _blinkTimer   = new QTimer(this);
  connect(_blinkTimer, SIGNAL(timeout()), this, SLOT(blinkEvent()));
  _blinkCursorTimer   = new QTimer(this);
  connect(_blinkCursorTimer, SIGNAL(timeout()), this, SLOT(blinkCursorEvent()));

  _linkTooltipTimer = new QTimer(this);
  _linkTooltipTimer->setSingleShot(true);
  connect(_linkTooltipTimer, &QTimer::timeout, this, &TerminalDisplay::showPendingLinkTooltip);

  setUsesMouse(true);
  setBracketedPasteMode(false);
  setColorTable(base_color_table);
  setMouseTracking(true);

  // Enable drag and drop
  setAcceptDrops(true); // attempt
  dragInfo.state = diNone;

  setFocusPolicy( Qt::WheelFocus );

  // enable input method support
  setAttribute(Qt::WA_InputMethodEnabled, true);

  // this is an important optimization, it tells Qt
  // that TerminalDisplay will handle repainting its entire area.
  setAttribute(Qt::WA_OpaquePaintEvent);

  _gridLayout = new QGridLayout(this);
  _gridLayout->setContentsMargins(0, 0, 0, 0);

  setLayout( _gridLayout );

  new AutoScrollHandler(this);
}

TerminalDisplay::~TerminalDisplay()
{
  gs_backgroundCache.detach(this);
  disconnect(_blinkTimer);
  disconnect(_blinkCursorTimer);
  if (_hideMouseTimer)
    disconnect(_hideMouseTimer.get());
  qApp->removeEventFilter( this );

  delete[] _image;

  delete _gridLayout;
  delete _outputSuspendedLabel;
  delete _filterChain;
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                             Display Operations                            */
/*                                                                           */
/* ------------------------------------------------------------------------- */

/**
 A table for emulating the simple (single width) unicode drawing chars.
 It represents the 250x - 257x glyphs. If it's zero, we can't use it.
 if it's not, it's encoded as follows: imagine a 5x5 grid where the points are numbered
 0 to 24 left to top, top to bottom. Each point is represented by the corresponding bit.

 Then, the pixels basically have the following interpretation:
 _|||_
 -...-
 -...-
 -...-
 _|||_

where _ = none
      | = vertical line.
      - = horizontal line.
 */


enum LineEncode
{
    TopL  = (1<<1),
    TopC  = (1<<2),
    TopR  = (1<<3),

    LeftT = (1<<5),
    Int11 = (1<<6),
    Int12 = (1<<7),
    Int13 = (1<<8),
    RightT = (1<<9),

    LeftC = (1<<10),
    Int21 = (1<<11),
    Int22 = (1<<12),
    Int23 = (1<<13),
    RightC = (1<<14),

    LeftB = (1<<15),
    Int31 = (1<<16),
    Int32 = (1<<17),
    Int33 = (1<<18),
    RightB = (1<<19),

    BotL  = (1<<21),
    BotC  = (1<<22),
    BotR  = (1<<23)
};

#include "LineFont.h"

static void drawLineChar(QPainter& paint, int x, int y, int w, int h, uint8_t code)
{
    //Calculate cell midpoints, end points.
    int cx = x + w/2;
    int cy = y + h/2;
    int ex = x + w - 1;
    int ey = y + h - 1;

    quint32 toDraw = LineChars[code];

    //Top _lines:
    if (toDraw & TopL)
        paint.drawLine(cx-1, y, cx-1, cy-2);
    if (toDraw & TopC)
        paint.drawLine(cx, y, cx, cy-2);
    if (toDraw & TopR)
        paint.drawLine(cx+1, y, cx+1, cy-2);

    //Bot _lines:
    if (toDraw & BotL)
        paint.drawLine(cx-1, cy+2, cx-1, ey);
    if (toDraw & BotC)
        paint.drawLine(cx, cy+2, cx, ey);
    if (toDraw & BotR)
        paint.drawLine(cx+1, cy+2, cx+1, ey);

    //Left _lines:
    if (toDraw & LeftT)
        paint.drawLine(x, cy-1, cx-2, cy-1);
    if (toDraw & LeftC)
        paint.drawLine(x, cy, cx-2, cy);
    if (toDraw & LeftB)
        paint.drawLine(x, cy+1, cx-2, cy+1);

    //Right _lines:
    if (toDraw & RightT)
        paint.drawLine(cx+2, cy-1, ex, cy-1);
    if (toDraw & RightC)
        paint.drawLine(cx+2, cy, ex, cy);
    if (toDraw & RightB)
        paint.drawLine(cx+2, cy+1, ex, cy+1);

    //Intersection points.
    if (toDraw & Int11)
        paint.drawPoint(cx-1, cy-1);
    if (toDraw & Int12)
        paint.drawPoint(cx, cy-1);
    if (toDraw & Int13)
        paint.drawPoint(cx+1, cy-1);

    if (toDraw & Int21)
        paint.drawPoint(cx-1, cy);
    if (toDraw & Int22)
        paint.drawPoint(cx, cy);
    if (toDraw & Int23)
        paint.drawPoint(cx+1, cy);

    if (toDraw & Int31)
        paint.drawPoint(cx-1, cy+1);
    if (toDraw & Int32)
        paint.drawPoint(cx, cy+1);
    if (toDraw & Int33)
        paint.drawPoint(cx+1, cy+1);

}

static void drawOtherChar(QPainter& paint, int x, int y, int w, int h, uchar code)
{
    //Calculate cell midpoints, end points.
    const int cx = x + w / 2;
    const int cy = y + h / 2;
    const int ex = x + w - 1;
    const int ey = y + h - 1;

    // Double dashes
    if (0x4C <= code && code <= 0x4F) {
        const int xHalfGap = qMax(w / 15, 1);
        const int yHalfGap = qMax(h / 15, 1);
        switch (code) {
        case 0x4D: // BOX DRAWINGS HEAVY DOUBLE DASH HORIZONTAL
            paint.drawLine(x, cy - 1, cx - xHalfGap - 1, cy - 1);
            paint.drawLine(x, cy + 1, cx - xHalfGap - 1, cy + 1);
            paint.drawLine(cx + xHalfGap, cy - 1, ex, cy - 1);
            paint.drawLine(cx + xHalfGap, cy + 1, ex, cy + 1);
            /* Falls through. */
        case 0x4C: // BOX DRAWINGS LIGHT DOUBLE DASH HORIZONTAL
            paint.drawLine(x, cy, cx - xHalfGap - 1, cy);
            paint.drawLine(cx + xHalfGap, cy, ex, cy);
            break;
        case 0x4F: // BOX DRAWINGS HEAVY DOUBLE DASH VERTICAL
            paint.drawLine(cx - 1, y, cx - 1, cy - yHalfGap - 1);
            paint.drawLine(cx + 1, y, cx + 1, cy - yHalfGap - 1);
            paint.drawLine(cx - 1, cy + yHalfGap, cx - 1, ey);
            paint.drawLine(cx + 1, cy + yHalfGap, cx + 1, ey);
            /* Falls through. */
        case 0x4E: // BOX DRAWINGS LIGHT DOUBLE DASH VERTICAL
            paint.drawLine(cx, y, cx, cy - yHalfGap - 1);
            paint.drawLine(cx, cy + yHalfGap, cx, ey);
            break;
        }
    }

    // Rounded corner characters
    else if (0x6D <= code && code <= 0x70) {
        const int r = w * 3 / 8;
        const int d = 2 * r;
        switch (code) {
        case 0x6D: // BOX DRAWINGS LIGHT ARC DOWN AND RIGHT
            paint.drawLine(cx, cy + r, cx, ey);
            paint.drawLine(cx + r, cy, ex, cy);
            paint.drawArc(cx, cy, d, d, 90 * 16, 90 * 16);
            break;
        case 0x6E: // BOX DRAWINGS LIGHT ARC DOWN AND LEFT
            paint.drawLine(cx, cy + r, cx, ey);
            paint.drawLine(x, cy, cx - r, cy);
            paint.drawArc(cx - d, cy, d, d, 0 * 16, 90 * 16);
            break;
        case 0x6F: // BOX DRAWINGS LIGHT ARC UP AND LEFT
            paint.drawLine(cx, y, cx, cy - r);
            paint.drawLine(x, cy, cx - r, cy);
            paint.drawArc(cx - d, cy - d, d, d, 270 * 16, 90 * 16);
            break;
        case 0x70: // BOX DRAWINGS LIGHT ARC UP AND RIGHT
            paint.drawLine(cx, y, cx, cy - r);
            paint.drawLine(cx + r, cy, ex, cy);
            paint.drawArc(cx, cy - d, d, d, 180 * 16, 90 * 16);
            break;
        }
    }

    // Diagonals
    else if (0x71 <= code && code <= 0x73) {
        switch (code) {
        case 0x71: // BOX DRAWINGS LIGHT DIAGONAL UPPER RIGHT TO LOWER LEFT
            paint.drawLine(ex, y, x, ey);
            break;
        case 0x72: // BOX DRAWINGS LIGHT DIAGONAL UPPER LEFT TO LOWER RIGHT
            paint.drawLine(x, y, ex, ey);
            break;
        case 0x73: // BOX DRAWINGS LIGHT DIAGONAL CROSS
            paint.drawLine(ex, y, x, ey);
            paint.drawLine(x, y, ex, ey);
            break;
        }
    }
}

// Block elements U+2580..U+259F (bars, halves, quadrants, shades). Drawn as
// rectangles that fill their share of the cell exactly, so neighbouring cells
// join without the seams and uneven steps a font's own glyphs leave when they
// are not exactly one cell big.
static void drawBlockChar(QPainter& paint, int x, int y, int w, int h, uint code)
{
    const QColor color = paint.pen().color();
    const int halfW = w / 2;
    const int halfH = h / 2;
    auto eighthsH = [h](int n) { return qMax(1, qRound(h * n / 8.0)); };
    auto eighthsW = [w](int n) { return qMax(1, qRound(w * n / 8.0)); };

    if (code == 0x2580)                             // upper half
        paint.fillRect(x, y, w, halfH, color);
    else if (code >= 0x2581 && code <= 0x2588)      // lower 1/8 ... full block
    {
        const int bh = code == 0x2588 ? h : (code == 0x2584 ? h - halfH : eighthsH(code - 0x2580));
        paint.fillRect(x, y + h - bh, w, bh, color);
    }
    else if (code >= 0x2589 && code <= 0x258F)      // left 7/8 ... 1/8
        paint.fillRect(x, y, code == 0x258C ? halfW : eighthsW(0x2590 - code), h, color);
    else if (code == 0x2590)                        // right half
        paint.fillRect(x + halfW, y, w - halfW, h, color);
    else if (code >= 0x2591 && code <= 0x2593)      // light, medium, dark shade
    {
        QColor shade(color);
        shade.setAlphaF(0.25 * (code - 0x2590));
        paint.fillRect(x, y, w, h, shade);
    }
    else if (code == 0x2594)                        // upper 1/8
        paint.fillRect(x, y, w, eighthsH(1), color);
    else if (code == 0x2595)                        // right 1/8
        paint.fillRect(x + w - eighthsW(1), y, eighthsW(1), h, color);
    else if (code >= 0x2596 && code <= 0x259F)      // quadrants
    {
        enum { UL = 1, UR = 2, LL = 4, LR = 8 };
        static const quint8 quadrants[] = { LL, LR, UL, UL|LL|LR, UL|LR, UL|UR|LL, UL|UR|LR, UR, UR|LL, UR|LL|LR };
        const quint8 q = quadrants[code - 0x2596];
        if (q & UL) paint.fillRect(x, y, halfW, halfH, color);
        if (q & UR) paint.fillRect(x + halfW, y, w - halfW, halfH, color);
        if (q & LL) paint.fillRect(x, y + halfH, halfW, h - halfH, color);
        if (q & LR) paint.fillRect(x + halfW, y + halfH, w - halfW, h - halfH, color);
    }
}

void TerminalDisplay::drawLineCharString(    QPainter& painter, int x, int y, const std::u32string& str,
                                    const Character* attributes) const
{
        const QPen& currentPen = painter.pen();

        if ( (attributes->rendition & RE_BOLD) && _boldIntense )
        {
            QPen boldPen(currentPen);
            boldPen.setWidth(3);
            painter.setPen( boldPen );
        }

        for (size_t i=0 ; i < str.length(); i++)
        {
            if (str[i] >= 0x2580)
            {
                drawBlockChar(painter, x + (_fontWidth * static_cast<int>(i)), y, _fontWidth, _fontHeight, static_cast<uint>(str[i]));
                continue;
            }
            uint8_t code = static_cast<uint8_t>(str[i] & 0xffU);
            if (LineChars[code])
                drawLineChar(painter, x + (_fontWidth*i), y, _fontWidth, _fontHeight, code);
            else
                drawOtherChar(painter, x + (_fontWidth * i), y, _fontWidth, _fontHeight, code);
        }

        painter.setPen( currentPen );
}

void TerminalDisplay::setKeyboardCursorShape(QTermWidget::KeyboardCursorShape shape)
{
    _cursorShape = shape;

    updateCursor();
}
QTermWidget::KeyboardCursorShape TerminalDisplay::keyboardCursorShape() const
{
    return _cursorShape;
}
void TerminalDisplay::setKeyboardCursorColor(bool useForegroundColor, const QColor& color)
{
    if (useForegroundColor)
        _cursorColor = QColor(); // an invalid color means that
                                 // the foreground color of the
                                 // current character should
                                 // be used

    else
        _cursorColor = color;
}
QColor TerminalDisplay::keyboardCursorColor() const
{
    return _cursorColor;
}

void TerminalDisplay::setOpacity(qreal opacity)
{
    _opacity = qBound(static_cast<qreal>(0), opacity, static_cast<qreal>(1));
}

void TerminalDisplay::setBackgroundImage(const QString& backgroundImage)
{
    if (_backgroundImage == backgroundImage)
        return;
    gs_backgroundCache.detach(this, _backgroundImage);
    _backgroundImage = backgroundImage;
    const bool haveImage = gs_backgroundCache.attach(this, _backgroundImage);
    if (!haveImage)
        _backgroundImage = QString();
    setAttribute(Qt::WA_OpaquePaintEvent, !haveImage);
}

void TerminalDisplay::setBackgroundMode(BackgroundMode mode)
{
    _backgroundMode = mode;
}

void TerminalDisplay::drawBackground(QPainter& painter, const QRect& rect, const QColor& backgroundColor, bool useOpacitySetting )
{
        // The whole widget rectangle is filled by the background color from
        // the color scheme set in setColorTable(), while the scrollbar is
        // left to the widget style for a consistent look.
        if ( useOpacitySetting )
        {
            if (testAttribute(Qt::WA_OpaquePaintEvent)) {
                QColor color(backgroundColor);
                color.setAlphaF(_opacity);

                painter.save();
                painter.setCompositionMode(QPainter::CompositionMode_Source);
                painter.fillRect(rect, color);
                painter.restore();
            }
        }
        else
            painter.fillRect(rect, backgroundColor);
}

void TerminalDisplay::drawCursor(QPainter& painter,
                                 const QRect& rect,
                                 const QColor& foregroundColor,
                                 const QColor& /*backgroundColor*/,
                                 bool& invertCharacterColor)
{
    QRectF cursorRect = rect;
    cursorRect.setHeight(_fontHeight - _lineSpacing - 1);
    cursorRect.translate(0,(rect.height()-cursorRect.height())/2.0);

    if (!_cursorBlinking)
    {
        if ( _cursorColor.isValid() )
            painter.setPen(_cursorColor);
        else
            painter.setPen(foregroundColor);

        // draw the cursor outline, adjusting the area so that
        // it is draw entirely inside 'rect'
        float halfStroke = qMax(1,painter.pen().width())/2.0f;
        cursorRect.adjust(halfStroke, halfStroke, -halfStroke, -halfStroke);

        if ( _cursorShape == Emulation::KeyboardCursorShape::BlockCursor )
        {
            if ( hasFocus() )
            {
                painter.setBrush(painter.pen().color());
                if ( !_cursorColor.isValid() )
                {
                    // invert the colour used to draw the text to ensure that the character at
                    // the cursor position is readable
                    invertCharacterColor = true;
                }
            }
            painter.drawRect(cursorRect);
        }
        else if ( _cursorShape == Emulation::KeyboardCursorShape::UnderlineCursor )
        {
            cursorRect.adjust(halfStroke, halfStroke, -halfStroke, -halfStroke);
            painter.drawLine(cursorRect.left(),
                             cursorRect.bottom(),
                             cursorRect.right(),
                             cursorRect.bottom());
        }
        else if ( _cursorShape == Emulation::KeyboardCursorShape::IBeamCursor )
        {
            cursorRect.adjust(halfStroke, halfStroke, -halfStroke, -halfStroke);
            painter.drawLine(cursorRect.left(),
                             cursorRect.top(),
                             cursorRect.left(),
                             cursorRect.bottom());
        }

    }
}

// Whether 'c' can be drawn as part of a longer piece of text and still land in
// its cell: the font has it (no fallback font steps in) and its advance is the
// font's usual one. Remembered per character until the font changes.
bool TerminalDisplay::isPlainChar(char16_t c) const
{
    if (_plainChars.empty())
        _plainChars.assign(0x10000, 0);
    quint8& known = _plainChars[c];
    if (known == 0)
    {
        const QFontMetricsF fm(font());
        const QChar ch(c);
        known = (!ch.isSurrogate() && fm.inFont(ch) && qAbs(fm.horizontalAdvance(ch) - _charAdvance) < 0.05) ? 1 : 2;
    }
    return known == 1;
}

// Draws 'str' with every character in its own cell, whatever the font says
// its advance is. cols[i] is the cell (counted from the start of 'rect') of
// the UTF-16 unit str[i]; several units share a cell when they form one
// character (a surrogate pair, a base letter with its combining marks).
//
// - Ordinary characters are drawn together, in pieces as long as possible;
//   the painter's font carries a letter spacing that makes their advance
//   exactly one cell (see fontChange()), so a piece cannot drift.
// - Anything else - a character from a fallback font, a wide one, one with
//   combining marks, any character of a font that is not fixed pitch - is
//   drawn alone: centred when narrower than its cell(s), scaled down to fit
//   when wider.
// So text never leaves the grid that the cursor, the selection and the mouse
// position are computed from.
void TerminalDisplay::drawGridText(QPainter& painter, const QRect& rect, const QString& str,
                                   const int* cols, int cells, int baseline)
{
    const qsizetype length = str.size();
    qsizetype pieceStart = -1;   // index in str of the piece being collected, or -1
    int pieceCell = 0;
    auto flush = [&](qsizetype end) {
        if (pieceStart < 0)
            return;
        painter.drawText(QPointF(rect.x() + pieceCell * _fontWidth, baseline), str.mid(pieceStart, end - pieceStart));
        pieceStart = -1;
    };

    for (qsizetype i = 0; i < length; )
    {
        // the characters of one cell, and how many cells it has to itself
        const int cell = qBound(0, cols[i], cells - 1);
        qsizetype j = i + 1;
        while (j < length && cols[j] == cols[i])
            ++j;
        const int span = (j < length ? qBound(cell + 1, cols[j], cells) : qMax(cell + 1, cells)) - cell;

        if (j - i == 1 && span == 1 && isPlainChar(str[i].unicode()))
        {
            if (pieceStart >= 0 && i - pieceStart >= _pieceLimit)
                flush(i);
            if (pieceStart < 0)
            {
                pieceStart = i;
                pieceCell = cell;
            }
        }
        else
        {
            flush(i);
            const QString text = str.mid(i, j - i);
            if (!(j - i == 1 && text[0].isSpace()))
            {
                const qreal room = span * _fontWidth;
                const qreal width = painter.fontMetrics().horizontalAdvance(text);
                const qreal x = rect.x() + cell * _fontWidth;
                if (width - room >= 1.0)
                {
                    painter.save();
                    painter.translate(x, baseline);
                    painter.scale(room / width, room / width);
                    painter.drawText(QPointF(0, 0), text);
                    painter.restore();
                }
                else
                    painter.drawText(QPointF(x + (room - width >= 1.0 ? qFloor((room - width) / 2) : 0), baseline), text);
            }
        }
        i = j;
    }
    flush(length);
}

void TerminalDisplay::drawCharacters(QPainter& painter,
                                     const QRect& rect,
                                     const std::u32string& text,
                                     const Character* style,
                                     bool invertCharacterColor)
{
    // don't draw text which is currently blinking
    if ( _blinking && (style->rendition & RE_BLINK) )
        return;

    // don't draw concealed characters
    if (style->rendition & RE_CONCEAL)
            return;

    // setup bold and underline
    // (bold only when the bold face fits the cells, see fontChange())
    const bool useBold = ((style->rendition & RE_BOLD) && _boldIntense && _boldFits) || font().bold();
    const bool useUnderline = style->rendition & RE_UNDERLINE || font().underline();
    const bool useItalic = style->rendition & RE_ITALIC || font().italic();
    const bool useStrikeOut = style->rendition & RE_STRIKEOUT || font().strikeOut();
    const bool useOverline = style->rendition & RE_OVERLINE || font().overline();

    // setup pen
    const CharacterColor& textColor = ( invertCharacterColor ? style->backgroundColor : style->foregroundColor );
    const QColor color = textColor.color(_colorTable);
    QPen pen = painter.pen();
    if ( pen.color() != color )
    {
        pen.setColor(color);
        painter.setPen(color);
    }

    // draw text
    if ( isLineCharString(text) )
    {
        drawLineCharString(painter,rect.x(),rect.y(),text,style);
        return;
    }

    // The text as UTF-16, with the cell each unit belongs to. drawContents()
    // says which cell each character of 'text' is in (_runColumns); for other
    // callers (the input method's pre-edit string) it follows from the
    // characters' widths.
    const bool haveColumns = _runColumns.size() == text.size();
    QString str;
    str.reserve(static_cast<qsizetype>(text.size()));
    QVarLengthArray<int, 256> cols;
    bool rightToLeft = false;
    int nextColumn = 0;
    for (size_t i = 0; i < text.size(); ++i)
    {
        const char32_t c = static_cast<char32_t>(text[i]);
        int column;
        if (haveColumns)
            column = _runColumns[i];
        else
        {
            const int width = konsole_wcwidth(static_cast<char32_t>(c));
            column = width > 0 ? nextColumn : qMax(0, nextColumn - 1);
            nextColumn += qMax(0, width);
        }
        if (c > 0xFFFF)
        {
            str += QChar(QChar::highSurrogate(c));
            str += QChar(QChar::lowSurrogate(c));
            cols.append(column);
        }
        else
            str += QChar(static_cast<char16_t>(c));
        cols.append(column);

        if (c >= 0x0590 && !rightToLeft)
        {
            switch (QChar::direction(c))
            {
            case QChar::DirR: case QChar::DirAL: case QChar::DirRLE: case QChar::DirRLO: case QChar::DirRLI:
                rightToLeft = true;
                break;
            default:
                break;
            }
        }
    }

    const int baseline = rect.y() + static_cast<int>(_lineSpacing) / 2 + _fontAscent;
    QFont font = painter.font();

    if (rightToLeft && _bidiEnabled)
    {
        // Right-to-left text is left to Qt as a whole, which reorders it for
        // display; it is not placed on the cell grid.
        font.setBold(useBold);
        font.setUnderline(useUnderline);
        font.setItalic(useItalic);
        font.setStrikeOut(useStrikeOut);
        font.setOverline(useOverline);
        painter.setFont(font);
        // Force using LTR as the document layout for the terminal area, because
        // there is no use cases for RTL emulator and RTL terminal application.
        painter.setLayoutDirection(Qt::LeftToRight);
        painter.drawText(rect.x(), baseline, str);
        return;
    }

    // Lines are drawn here, not by the font: a font's own underline would be
    // placed by the text's natural width, not by its cells.
    font.setBold(useBold);
    font.setItalic(useItalic);
    font.setUnderline(false);
    font.setStrikeOut(false);
    font.setOverline(false);
    if (_letterSpacing != 0)
        font.setLetterSpacing(QFont::AbsoluteSpacing, _letterSpacing);
    if (font != painter.font())
        painter.setFont(font);

    const int cells = qMax(1, qMax(rect.width() / _fontWidth, cols.isEmpty() ? 1 : cols.last() + 1));
    drawGridText(painter, rect, str, cols.constData(), cells, baseline);

    if (useUnderline || useStrikeOut || useOverline)
    {
        const QFontMetricsF fm(font, painter.device());
        const qreal thickness = qMax<qreal>(1, qRound(fm.lineWidth()));
        auto hline = [&](qreal y) { painter.fillRect(QRectF(rect.x(), qRound(y), rect.width(), thickness), color); };
        if (useUnderline)
            hline(qMin<qreal>(baseline + fm.underlinePos(), rect.bottom() + 1 - thickness));
        if (useStrikeOut)
            hline(baseline - fm.strikeOutPos());
        if (useOverline)
            hline(qMax<qreal>(baseline - fm.overlinePos(), rect.y()));
    }
}

void TerminalDisplay::drawTextFragment(QPainter& painter ,
                                       const QRect& rect,
                                       const std::u32string& text,
                                       const Character* style)
{
    painter.save();

    // Nothing of a row is drawn above or below it: a tall glyph from a fallback
    // font (CJK, emoji) would otherwise leave marks in the neighbouring rows,
    // which are not repainted with it. Sideways it may overhang (italics).
    painter.setClipRect(QRect(rect.x() - 4 * _fontWidth, rect.y(), rect.width() + 8 * _fontWidth, rect.height()),
                        Qt::IntersectClip);

    // setup painter
    const QColor foregroundColor = style->foregroundColor.color(_colorTable);
    const QColor backgroundColor = style->backgroundColor.color(_colorTable);

    // draw background if different from the display's background color
    if ( backgroundColor != palette().window().color() )
        drawBackground(painter,rect,backgroundColor,
                       false /* do not use transparency */);

    // draw cursor shape if the current character is the cursor
    // this may alter the foreground and background colors
    bool invertCharacterColor = false;
    if ( style->rendition & RE_CURSOR )
        drawCursor(painter,rect,foregroundColor,backgroundColor,invertCharacterColor);

    // draw text
    drawCharacters(painter,rect,text,style,invertCharacterColor);

    painter.restore();
}

void TerminalDisplay::setRandomSeed(uint randomSeed) { _randomSeed = randomSeed; }
uint TerminalDisplay::randomSeed() const { return _randomSeed; }

#if 0
/*!
    Set XIM Position
*/
void TerminalDisplay::setCursorPos(const int curx, const int cury)
{
    QPoint tL  = contentsRect().topLeft();
    int    tLx = tL.x();
    int    tLy = tL.y();

    int xpos, ypos;
    ypos = _topMargin + tLy + _fontHeight*(cury-1) + _fontAscent;
    xpos = _leftMargin + tLx + _fontWidth*curx;
    //setMicroFocusHint(xpos, ypos, 0, _fontHeight); //### ???
    // fprintf(stderr, "x/y = %d/%d\txpos/ypos = %d/%d\n", curx, cury, xpos, ypos);
    _cursorLine = cury;
    _cursorCol = curx;
}
#endif

// scrolls the image by 'lines', down if lines > 0 or up otherwise.
//
// the terminal emulation keeps track of the scrolling of the character
// image as it receives input, and when the view is updated, it calls scrollImage()
// with the final scroll amount.  this improves performance because scrolling the
// display is much cheaper than re-rendering all the text for the
// part of the image which has moved up or down.
// Instead only new lines have to be drawn
void TerminalDisplay::scrollImage(int lines , const QRect& screenWindowRegion)
{
    // if the flow control warning is enabled this will interfere with the
    // scrolling optimizations and cause artifacts.  the simple solution here
    // is to just disable the optimization whilst it is visible
    if ( _outputSuspendedLabel && _outputSuspendedLabel->isVisible() )
        return;

    // constrain the region to the display
    // the bottom of the region is capped to the number of lines in the display's
    // internal image - 2, so that the height of 'region' is strictly less
    // than the height of the internal image.
    QRect region = screenWindowRegion;
    region.setBottom( qMin(region.bottom(),this->_lines-2) );

    // return if there is nothing to do
    if (    lines == 0
         || _image == nullptr
         || !region.isValid()
         || (region.top() + abs(lines)) >= region.bottom()
         || this->_lines <= region.height() ) return;

    // hide terminal size label to prevent it being scrolled
    if (_resizeWidget && _resizeWidget->isVisible())
        _resizeWidget->hide();

    // Note:  With Qt 4.4 the left edge of the scrolled area must be at 0
    // to get the correct (newly exposed) part of the widget repainted.
    //
    // The right edge must be before the left edge of the scroll bar to
    // avoid triggering a repaint of the entire widget, the distance is
    // given by SCROLLBAR_CONTENT_GAP
    //
    // Set the QT_FLUSH_PAINT environment variable to '1' before starting the
    // application to monitor repainting.
    //
    int scrollBarWidth = _scrollBar->isHidden() ? 0 :
                         _scrollBar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, _scrollBar) ?
                         0 : _scrollBar->width();
    const int SCROLLBAR_CONTENT_GAP = scrollBarWidth == 0 ? 0 : 1;
    QRect scrollRect;
    if ( _scrollbarLocation == QTermWidget::ScrollBarLeft )
    {
        scrollRect.setLeft(scrollBarWidth+SCROLLBAR_CONTENT_GAP);
        scrollRect.setRight(width());
    }
    else
    {
        scrollRect.setLeft(0);
        scrollRect.setRight(width() - scrollBarWidth - SCROLLBAR_CONTENT_GAP);
    }
    void* firstCharPos = &_image[ region.top() * this->_columns ];
    void* lastCharPos = &_image[ (region.top() + abs(lines)) * this->_columns ];

    int top = _topMargin + (region.top() * _fontHeight);
    int linesToMove = region.height() - abs(lines);
    int bytesToMove = linesToMove *
                      this->_columns *
                      sizeof(Character);

    Q_ASSERT( linesToMove > 0 );
    Q_ASSERT( bytesToMove > 0 );

    //scroll internal image
    if ( lines > 0 )
    {
        // check that the memory areas that we are going to move are valid
        Q_ASSERT( (char*)lastCharPos + bytesToMove <
                  (char*)(_image + (this->_lines * this->_columns)) );

        Q_ASSERT( (lines*this->_columns) < _imageSize );

        //scroll internal image down
        memmove( firstCharPos , lastCharPos , bytesToMove );

        //set region of display to scroll
        scrollRect.setTop(top);
    }
    else
    {
        // check that the memory areas that we are going to move are valid
        Q_ASSERT( (char*)firstCharPos + bytesToMove <
                  (char*)(_image + (this->_lines * this->_columns)) );

        //scroll internal image up
        memmove( lastCharPos , firstCharPos , bytesToMove );

        //set region of the display to scroll
        scrollRect.setTop(top + abs(lines) * _fontHeight);
    }
    scrollRect.setHeight(linesToMove * _fontHeight );

    Q_ASSERT(scrollRect.isValid() && !scrollRect.isEmpty());

    //scroll the display vertically to match internal _image
    scroll( 0 , _fontHeight * (-lines) , scrollRect );
}

QRegion TerminalDisplay::hotSpotRegion() const
{
    QRegion region;
    const auto hotSpots = _filterChain->hotSpots();
    for( Filter::HotSpot* const hotSpot : hotSpots )
    {
        QRect r;
        if (hotSpot->startLine()==hotSpot->endLine()) {
            r.setLeft(hotSpot->startColumn());
            r.setTop(hotSpot->startLine());
            r.setRight(hotSpot->endColumn());
            r.setBottom(hotSpot->endLine());
            region |= imageToWidget(r);;
        } else {
            r.setLeft(hotSpot->startColumn());
            r.setTop(hotSpot->startLine());
            r.setRight(_columns);
            r.setBottom(hotSpot->startLine());
            region |= imageToWidget(r);;
            for ( int line = hotSpot->startLine()+1 ; line < hotSpot->endLine() ; line++ ) {
                r.setLeft(0);
                r.setTop(line);
                r.setRight(_columns);
                r.setBottom(line);
                region |= imageToWidget(r);;
            }
            r.setLeft(0);
            r.setTop(hotSpot->endLine());
            r.setRight(hotSpot->endColumn());
            r.setBottom(hotSpot->endLine());
            region |= imageToWidget(r);;
        }
    }
    return region;
}

void TerminalDisplay::processFilters()
{
    if (!_screenWindow)
        return;

    QRegion preUpdateHotSpots = hotSpotRegion();

    // use _screenWindow->getImage() here rather than _image because
    // other classes may call processFilters() when this display's
    // ScreenWindow emits a scrolled() signal - which will happen before
    // updateImage() is called on the display and therefore _image is
    // out of date at this point
    int fullCols;
    Character *image = _screenWindow->getUncutImage(fullCols);
    _filterChain->setImage( image, _screenWindow->windowLines(), fullCols, _screenWindow->getLineProperties() );
    _filterChain->process();

    QRegion postUpdateHotSpots = hotSpotRegion();

    update( preUpdateHotSpots | postUpdateHotSpots );
}

void TerminalDisplay::updateImage()
{
  if ( !_screenWindow )
      return;

  // optimization - scroll the existing image where possible and
  // avoid expensive text drawing for parts of the image that
  // can simply be moved up or down
  scrollImage( _screenWindow->scrollCount() ,
               _screenWindow->scrollRegion() );
  _screenWindow->resetScrollCount();

  if (!_image) {
     // Create _image.
     // The emitted changedContentSizeSignal also leads to getImage being recreated, so do this first.
     updateImageSize();
  }

  Character* const newimg = _screenWindow->getImage();
  int lines = _screenWindow->windowLines();
  int columns = _screenWindow->windowColumns();

  setScroll( _screenWindow->currentLine() , _screenWindow->lineCount() );

  Q_ASSERT( this->_usedLines <= this->_lines );
  Q_ASSERT( this->_usedColumns <= this->_columns );

  int y,x,len;

  QPoint tL  = contentsRect().topLeft();
  int    tLx = tL.x();
  int    tLy = tL.y();
  _hasBlinker = false;

  CharacterColor cf;       // undefined
  CharacterColor _clipboard;       // undefined
  int cr  = -1;   // undefined

  const int linesToUpdate = qMin(this->_lines, qMax(0,lines  ));
  const int columnsToUpdate = qMin(this->_columns,qMax(0,columns));

  char32_t *disstrU = new char32_t[columnsToUpdate];
  char *dirtyMask = new char[columnsToUpdate+2];
  QRegion dirtyRegion;

  for (y = 0; y < linesToUpdate; ++y)
  {
    const Character*       currentLine = &_image[y*this->_columns];
    const Character* const newLine = &newimg[y*columns];

    bool updateLine = false;

    // The dirty mask indicates which characters need repainting. We also
    // mark surrounding neighbours dirty, in case the character exceeds
    // its cell boundaries
    memset(dirtyMask, 0, columnsToUpdate+2);

    for( x = 0 ; x < columnsToUpdate ; ++x)
    {
        if ( newLine[x] != currentLine[x] )
        {
            dirtyMask[x] = true;
        }
    }

    if (!_resizing) { // not while _resizing, we're expecting a paintEvent
    for (x = 0; x < columnsToUpdate; ++x)
    {
      if ((newLine[x].rendition & RE_BLINK) != 0) {
        _hasBlinker = true;
      }
      // lvdterm: also where the new cell is empty (the rest of a line in the
      // scrollback), or the text that was there would stay on the screen
      if (dirtyMask[x])
        updateLine = true;
    }
    }

    //both the top and bottom halves of double height _lines must always be redrawn
    //although both top and bottom halves contain the same characters, only
    //the top one is actually
    //drawn.
    if (_lineProperties.count() > y) {
        if ((_lineProperties[y] & LINE_DOUBLEHEIGHT) != 0) {
            updateLine = true;
        }
    }

    // if the characters on the line are different in the old and the new _image
    // then this line must be repainted.
    if (updateLine)
    {
        // add the area occupied by this line to the region which needs to be
        // repainted
        QRect dirtyRect = QRect( _leftMargin+tLx ,
                                 _topMargin+tLy+_fontHeight*y ,
                                 _fontWidth * columnsToUpdate ,
                                 _fontHeight );

        dirtyRegion |= dirtyRect;
    }

    // replace the line of characters in the old _image with the
    // current line of the new _image
    memcpy((void*)currentLine,(const void*)newLine,columnsToUpdate*sizeof(Character));
  }

  // if the new _image is smaller than the previous _image, then ensure that the area
  // outside the new _image is cleared
  if ( linesToUpdate < _usedLines )
  {
    dirtyRegion |= QRect(   _leftMargin+tLx ,
                            _topMargin+tLy+_fontHeight*linesToUpdate ,
                            _fontWidth * this->_columns ,
                            _fontHeight * (_usedLines-linesToUpdate) );
  }
  _usedLines = linesToUpdate;

  if ( columnsToUpdate < _usedColumns )
  {
    dirtyRegion |= QRect(   _leftMargin+tLx+columnsToUpdate*_fontWidth ,
                            _topMargin+tLy ,
                            _fontWidth * (_usedColumns-columnsToUpdate) ,
                            _fontHeight * this->_lines );
  }
  _usedColumns = columnsToUpdate;

  dirtyRegion |= _inputMethodData.previousPreeditRect;

  // update the parts of the display which have changed
  update(dirtyRegion);

  if ( _hasBlinker && !_blinkTimer->isActive()) _blinkTimer->start( TEXT_BLINK_DELAY );
  if (!_hasBlinker && _blinkTimer->isActive()) { _blinkTimer->stop(); _blinking = false; }
  delete[] dirtyMask;
  delete[] disstrU;

}

void TerminalDisplay::showResizeNotification()
{
  if (_terminalSizeHint && isVisible())
  {
     if (_terminalSizeStartup) {
               _terminalSizeStartup=false;
       return;
     }
     if (!_resizeWidget)
     {
         const QString label = tr("Size: XXX x XXX");
        _resizeWidget = new QLabel(label, this);
        _resizeWidget->setMinimumWidth(_resizeWidget->fontMetrics().horizontalAdvance(label));
        _resizeWidget->setMinimumHeight(_resizeWidget->sizeHint().height());
        _resizeWidget->setAlignment(Qt::AlignCenter);

        _resizeWidget->setStyleSheet(QLatin1String("background-color:palette(window);border-style:solid;border-width:1px;border-color:palette(dark)"));

        _resizeTimer = new QTimer(this);
        _resizeTimer->setSingleShot(true);
        connect(_resizeTimer, SIGNAL(timeout()), _resizeWidget, SLOT(hide()));
     }
     _resizeWidget->setText(tr("Size: %1 x %2").arg(_columns).arg(_lines));
     _resizeWidget->move((width()-_resizeWidget->width())/2,
                         (height()-_resizeWidget->height())/2+20);
     _resizeWidget->show();
     _resizeTimer->start(1000);
  }
}

void TerminalDisplay::setBlinkingCursor(bool blink)
{
  _hasBlinkingCursor=blink;

  if (blink && !_blinkCursorTimer->isActive() && hasFocus())
  {
      // QApplication::cursorFlashTime() may be negative, and a too fast
      // blinking is not good. Also, see TerminalDisplay::keyPressEvent.
      _blinkCursorTimer->start(std::max(QApplication::cursorFlashTime(), 1000) / 2);
  }

  if (!blink && _blinkCursorTimer->isActive())
  {
    _blinkCursorTimer->stop();
    if (_cursorBlinking)
      blinkCursorEvent();
    else
      _cursorBlinking = false;
  }
}

void TerminalDisplay::setBlinkingTextEnabled(bool blink)
{
    _allowBlinkingText = blink;

    if (blink && !_blinkTimer->isActive() && hasFocus())
        _blinkTimer->start(TEXT_BLINK_DELAY);

    if (!blink && _blinkTimer->isActive())
    {
        _blinkTimer->stop();
        _blinking = false;
    }
}

void TerminalDisplay::focusOutEvent(QFocusEvent*)
{
    // trigger a repaint of the cursor so that it is both visible (in case
    // it was hidden during blinking)
    // and drawn in a focused out state
    _cursorBlinking = false;
    updateCursor();
    _blinkCursorTimer->stop();

    if (_blinking)
        blinkEvent();

    _blinkTimer->stop();

    // This signal should be emitted only in the end
    // because the focus may change in response to it.
    emit termLostFocus();
}
void TerminalDisplay::focusInEvent(QFocusEvent*)
{
    if (_hasBlinkingCursor)
    {
        // see TerminalDisplay::setBlinkingCursor
        _blinkCursorTimer->start(std::max(QApplication::cursorFlashTime(), 1000) / 2);
    }
    updateCursor();

    if (_hasBlinker)
        _blinkTimer->start(TEXT_BLINK_DELAY);

    // This signal should be emitted only in the end
    // because the focus may change in response to it.
    emit termGetFocus();
}

void TerminalDisplay::enterEvent(QEnterEvent* event)
{
  if (gs_deadSpot.x() < 0 && _hideMouseTimer
      // NOTE: scrollBar->underMouse() doesn't work here
      && !_scrollBar->rect().contains(_scrollBar->mapFromParent(event->position().toPoint())))
  {
    gs_futureDeadSpot = event->position().toPoint();
    _hideMouseTimer->start(_mouseAutohideDelay);
  }
  QWidget::enterEvent(event);
}

void TerminalDisplay::leaveEvent(QEvent* event)
{
  if (gs_deadSpot.x() > -1)
  {
    gs_deadSpot = QPoint(-1,-1);
    QApplication::restoreOverrideCursor();
  }
  clearLinkTooltip();
  QWidget::leaveEvent(event);
}

void TerminalDisplay::paintEvent( QPaintEvent* pe )
{
  QPainter paint(this);
  QRect cr = contentsRect();

  if (!_backgroundImage.isEmpty())
  {
    QColor background = _colorTable[DEFAULT_BACK_COLOR].color;
    if (_opacity < static_cast<qreal>(1))
    {
        background.setAlphaF(_opacity);
        paint.save();
        paint.setCompositionMode(QPainter::CompositionMode_Source);
        paint.fillRect(cr, background);
        paint.restore();
    }
    else
    {
        paint.fillRect(cr, background);
    }

    paint.save();
    paint.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);

    if (!(_scrollbarLocation == QTermWidget::NoScrollBar ||
          _scrollBar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, _scrollBar)))
    {
        const int sw = _scrollBar->width();
        if (_scrollbarLocation == QTermWidget::ScrollBarRight)
            cr.setRight(cr.right() - sw);
        else if (_scrollbarLocation == QTermWidget::ScrollBarLeft)
            cr.setLeft(cr.left() + sw);
    }

    QPixmap pix = gs_backgroundCache.pixmap(_backgroundImage);
    QRect bgr = pix.rect();
    switch (_backgroundMode)
    {
        case Stretch:
        { // scale the image without keeping its proportions to fill the screen
            bgr = cr;
            break;
        }
        case Zoom:
            // zoom in/out the image to fit it
            [[fallthrough]];
        case Fill:
            // zoom in/out the image to fill all empty space
            [[fallthrough]];
        case Fit:
        { // if the image is bigger than the terminal, zoom it out to fit it
            if (_backgroundMode != Fit || bgr.width() > cr.width() || bgr.height() > cr.height())
            {
                qreal wRatio = static_cast<qreal>(cr.width()) / bgr.width();
                qreal hRatio = static_cast<qreal>(cr.height()) / bgr.height();
                if ((_backgroundMode != Fill && wRatio > hRatio) ||
                    (_backgroundMode == Fill && wRatio < hRatio))
                {
                    bgr.setWidth(qRound(bgr.width() * hRatio));
                    bgr.setHeight(cr.height());
                }
                else
                {
                    bgr.setHeight(qRound(bgr.height() * wRatio));
                    bgr.setWidth(cr.width());
                }
            }
            bgr.moveCenter(cr.center());
            break;
        }
        // position the image without scaling/zooming
        case Center:        bgr.moveCenter(cr.center());            break;
        case TopLeft:       bgr.moveTopLeft(cr.topLeft());          break;
        case TopRight:      bgr.moveTopRight(cr.topRight());        break;
        case BottomLeft:    bgr.moveBottomLeft(cr.bottomLeft());    break;
        case BottomRight:   bgr.moveBottomRight(cr.bottomRight());  break;
        case Tiled:
        {
            paint.setBrush(pix);
            paint.setBrushOrigin(cr.topLeft());
            break;
        }
        case None:
            bgr.moveTopLeft(cr.topLeft());
            [[fallthrough]];
        default:
            break;
    }

    if (_backgroundMode == Tiled)
        paint.drawRect(cr);
    else
        paint.drawPixmap(bgr, pix, pix.rect());
    paint.restore();
    cr = contentsRect();
  }

  if(_drawTextTestFlag)
  {
    calDrawTextAdditionHeight(paint);
  }

  const QRegion regToDraw = pe->region() & cr;
  for (auto rect = regToDraw.begin(); rect != regToDraw.end(); rect++)
  {
    drawBackground(paint,*rect,palette().window().color(),
                   true /* use opacity setting */);
    drawContents(paint, *rect);
  }
  drawInputMethodPreeditString(paint,preeditRect());
  paintFilters(paint);
  paintSearchHighlight(paint);
}

void TerminalDisplay::setSearchHighlight(const QRegularExpression &pattern)
{
    if (pattern == _searchHighlight)
        return;
    _searchHighlight = pattern;
    update();
}

// lvdterm: a translucent mark over every match in the lines on screen. The
// text of a line is taken one UTF-16 unit per column, so that a match's
// position in it is its column: what does not fit in one unit (the second
// half of a wide character, characters above U+FFFF, combining sequences)
// stands as a character that matches nothing.
void TerminalDisplay::paintSearchHighlight(QPainter &paint)
{
    if (!_image || _searchHighlight.pattern().isEmpty() || !_searchHighlight.isValid())
        return;

    const QColor fill(255, 190, 0, 85);
    QString text(_columns, QLatin1Char(' '));
    for (int y = 0; y < _lines; y++)
    {
        const Character *line = &_image[loc(0, y)];
        for (int x = 0; x < _columns; x++)
        {
            const char32_t c = line[x].character;
            const bool single = c != 0 && c <= 0xFFFF && !(line[x].rendition & RE_EXTENDED_CHAR) && !QChar::isSurrogate(c);
            text[x] = single ? QChar(static_cast<char16_t>(c)) : QChar(0xFFFC);
        }

        QRegularExpressionMatchIterator matches = _searchHighlight.globalMatch(text);
        while (matches.hasNext())
        {
            const QRegularExpressionMatch match = matches.next();
            if (match.capturedLength() > 0)
                paint.fillRect(imageToWidget(QRect(static_cast<int>(match.capturedStart()), y, static_cast<int>(match.capturedLength()), 1)), fill);
        }
    }
}

QPoint TerminalDisplay::cursorPosition() const
{
    if (_screenWindow)
        return _screenWindow->cursorPosition();
    else
        return {0,0};
}

QRect TerminalDisplay::preeditRect() const
{
    const int preeditLength = string_width(_inputMethodData.preeditString);

    if ( preeditLength == 0 )
        return {};

    return QRect(_leftMargin + _fontWidth*cursorPosition().x(),
                 _topMargin + _fontHeight*cursorPosition().y(),
                 _fontWidth*preeditLength,
                 _fontHeight);
}

void TerminalDisplay::drawInputMethodPreeditString(QPainter& painter , const QRect& rect)
{
    if ( _inputMethodData.preeditString.empty() )
        return;

    const QPoint cursorPos = cursorPosition();

    bool invertColors = false;
    const QColor background = _colorTable[DEFAULT_BACK_COLOR].color;
    const QColor foreground = _colorTable[DEFAULT_FORE_COLOR].color;
    const Character* style = &_image[loc(cursorPos.x(),cursorPos.y())];

    drawBackground(painter,rect,background,true);
    drawCursor(painter,rect,foreground,background,invertColors);
    drawCharacters(painter,rect,_inputMethodData.preeditString,style,invertColors);

    _inputMethodData.previousPreeditRect = rect;
}

FilterChain* TerminalDisplay::filterChain() const
{
    return _filterChain;
}

void TerminalDisplay::paintFilters(QPainter& painter)
{
    // get color of character under mouse and use it to draw
    // lines for filters
    QPoint cursorPos = mapFromGlobal(QCursor::pos());
    int cursorLine;
    int cursorColumn;
    int leftMargin = _leftBaseMargin
                     + ((_scrollbarLocation == QTermWidget::ScrollBarLeft
                         && !_scrollBar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, _scrollBar))
                        ? _scrollBar->width() : 0);

    getCharacterPosition( cursorPos , cursorLine , cursorColumn );
    Character cursorCharacter = _image[loc(cursorColumn,cursorLine)];

    painter.setPen( QPen(cursorCharacter.foregroundColor.color(colorTable())) );

    // iterate over hotspots identified by the display's currently active filters
    // and draw appropriate visuals to indicate the presence of the hotspot

    QList<Filter::HotSpot*> spots = _filterChain->hotSpots();
    QListIterator<Filter::HotSpot*> iter(spots);
    while (iter.hasNext())
    {
        Filter::HotSpot* spot = iter.next();

        QRegion region;
        if ( spot->type() == Filter::HotSpot::Link ) {
            QRect r;
            if (spot->startLine()==spot->endLine()) {
                r.setCoords( spot->startColumn()*_fontWidth + 1 + leftMargin,
                             spot->startLine()*_fontHeight + 1 + _topBaseMargin,
                             spot->endColumn()*_fontWidth - 1 + leftMargin,
                             (spot->endLine()+1)*_fontHeight - 1 + _topBaseMargin );
                region |= r;
            } else {
                r.setCoords( spot->startColumn()*_fontWidth + 1 + leftMargin,
                             spot->startLine()*_fontHeight + 1 + _topBaseMargin,
                             _columns*_fontWidth - 1 + leftMargin,
                             (spot->startLine()+1)*_fontHeight - 1 + _topBaseMargin );
                region |= r;
                for ( int line = spot->startLine()+1 ; line < spot->endLine() ; line++ ) {
                    r.setCoords( 0*_fontWidth + 1 + leftMargin,
                                 line*_fontHeight + 1 + _topBaseMargin,
                                 _columns*_fontWidth - 1 + leftMargin,
                                 (line+1)*_fontHeight - 1 + _topBaseMargin );
                    region |= r;
                }
                r.setCoords( 0*_fontWidth + 1 + leftMargin,
                             spot->endLine()*_fontHeight + 1 + _topBaseMargin,
                             spot->endColumn()*_fontWidth - 1 + leftMargin,
                             (spot->endLine()+1)*_fontHeight - 1 + _topBaseMargin );
                region |= r;
            }
        }

        for ( int line = spot->startLine() ; line <= spot->endLine() ; line++ )
        {
            int startColumn = 0;
            int endColumn = _columns-1; // TODO use number of _columns which are actually
                                        // occupied on this line rather than the width of the
                                        // display in _columns

            // ignore whitespace at the end of the lines
            while ( QChar::isSpace(_image[loc(endColumn,line)].character) && endColumn > 0 )
                endColumn--;

            // increment here because the column which we want to set 'endColumn' to
            // is the first whitespace character at the end of the line
            endColumn++;

            if ( line == spot->startLine() )
                startColumn = spot->startColumn();
            if ( line == spot->endLine() )
                endColumn = spot->endColumn();

            // subtract one pixel from
            // the right and bottom so that
            // we do not overdraw adjacent
            // hotspots
            //
            // subtracting one pixel from all sides also prevents an edge case where
            // moving the mouse outside a link could still leave it underlined
            // because the check below for the position of the cursor
            // finds it on the border of the target area
            QRect r;
            r.setCoords( startColumn*_fontWidth + 1 + leftMargin,
                         line*_fontHeight + 1 + _topBaseMargin,
                         endColumn*_fontWidth - 1 + leftMargin,
                         (line+1)*_fontHeight - 1 + _topBaseMargin );
            // Underline link hotspots
            if ( spot->type() == Filter::HotSpot::Link )
            {
                QFontMetrics metrics(font());

                // find the baseline (which is the invisible line that the characters in the font sit on,
                // with some having tails dangling below)
                int baseline = r.bottom() - metrics.descent();
                // find the position of the underline below that
                int underlinePos = baseline + metrics.underlinePos();
                if ( region.contains( mapFromGlobal(QCursor::pos()) ) ){
                    painter.drawLine( r.left() , underlinePos ,
                                      r.right() , underlinePos );
                }
            }
            // Marker hotspots simply have a transparent rectanglular shape
            // drawn on top of them
            else if ( spot->type() == Filter::HotSpot::Marker )
            {
            //TODO - Do not use a hardcoded colour for this
                painter.fillRect(r,QBrush(QColor(255,0,0,120)));
            }
        }
    }
}

QRect TerminalDisplay::calculateTextArea(int topLeftX, int topLeftY, int startColumn, int line, int length,
                                         const QTransform &textScale) {
  // NOTE: Only the origin offset should be mapped inversely for double width/height lines.
  QPoint origin = textScale.inverted().map(QPoint(_leftMargin + topLeftX, _topMargin + topLeftY));
  int left = _fontWidth * startColumn;
  int top = _fontHeight * line;
  int width = _fontWidth * length;
  return {origin.x() + left,
          origin.y() + top,
          width,
          _fontHeight};
}

// lvdterm: whether the character in a cell of _image also takes the next one.
// An empty next cell alone doesn't say so: lines in the scrollback are filled up
// with empty cells after their last character.
bool TerminalDisplay::isDoubleWidth(int index) const
{
    const Character& cell = _image[index];
    if (cell.character == 0 || _image[qMin(index + 1, _imageSize)].character != 0)
        return false;
    char32_t c = cell.character;
    if (cell.rendition & RE_EXTENDED_CHAR)
    {
        ushort length = 0;
        const uint* chars = ExtendedCharTable::instance.lookupExtendedChar(cell.character, length);
        if (!chars || length == 0)
            return false;
        c = chars[0];
        if (c >= 0x1F1E6 && c <= 0x1F1FF)
            return true; // a flag: two regional indicators, a cell each
    }
    // a combining mark with nothing to combine with is given two cells
    return konsole_wcwidth(c) != 1;
}

void TerminalDisplay::drawContents(QPainter &paint, const QRect &rect)
{
  QPoint tL  = contentsRect().topLeft();
  int    tLx = tL.x();
  int    tLy = tL.y();

  int lux = qMin(_usedColumns-1, qMax(0,(rect.left()   - tLx - _leftMargin ) / _fontWidth));
  int luy = qMin(_usedLines-1,   qMax(0,(rect.top()    - tLy - _topMargin  ) / _fontHeight));
  int rlx = qMin(_usedColumns-1, qMax(0,(rect.right()  - tLx - _leftMargin ) / _fontWidth));
  int rly = qMin(_usedLines-1,   qMax(0,(rect.bottom() - tLy - _topMargin  ) / _fontHeight));

  const int numberOfColumns = _usedColumns;
  std::u32string unistr;
  unistr.reserve(numberOfColumns);
  for (int y = luy; y <= rly; y++)
  {
    quint32 c = _image[loc(lux,y)].character;
    int x = lux;
    if(!c && x)
      x--; // Search for start of multi-column character
    for (; x <= rlx; x++)
    {
      int len = 1;
      int p = 0;

      // reset our buffer to the number of columns
      int bufferSize = numberOfColumns;
      unistr.resize(bufferSize);

      // is this a single character or a sequence of characters ?
      if ( _image[loc(x,y)].rendition & RE_EXTENDED_CHAR )
      {
        // sequence of characters
        ushort extendedCharLength = 0;
        uint* chars = ExtendedCharTable::instance
                        .lookupExtendedChar(_image[loc(x,y)].character,extendedCharLength);
        if (chars)
        {
            Q_ASSERT(extendedCharLength > 1);
            bufferSize += extendedCharLength - 1;
            unistr.resize(bufferSize);
            for ( int index = 0 ; index < extendedCharLength ; index++ )
            {
                Q_ASSERT( p < bufferSize );
                unistr[p++] = chars[index];
            }
        }
      }
      else
      {
        // single character
        c = _image[loc(x,y)].character;
        if (c)
        {
             Q_ASSERT( p < bufferSize );
             unistr[p++] = c; //fontMap(c);
        }
      }

      const bool lineDraw = isLineChar(_image[loc(x,y)]);
      const bool doubleWidth = isDoubleWidth(loc(x,y));
      const bool empty = _image[loc(x,y)].character == 0;
      const CharacterColor currentForeground = _image[loc(x,y)].foregroundColor;
      const CharacterColor currentBackground = _image[loc(x,y)].backgroundColor;
      const quint16 currentRendition = _image[loc(x,y)].rendition;

      // the cell (counted from x) of each character put in unistr: all of the
      // first cell's so far
      _runColumns.assign(p, 0);

      // Characters are placed on the cell grid one by one when drawn, so a
      // run only ends where the colours or the style change (or the kind of
      // character: line graphics, double width, or the empty cells after a
      // line's last character, which are not room for that one to spread into).
      while (!doubleWidth && x+len <= rlx &&
             _image[loc(x+len,y)].foregroundColor == currentForeground &&
             _image[loc(x+len,y)].backgroundColor == currentBackground &&
             _image[loc(x+len,y)].rendition == currentRendition &&
             (_image[loc(x+len,y)].character == 0) == empty &&
             !isDoubleWidth(loc(x+len,y)) &&
             isLineChar(_image[loc(x+len,y)]) == lineDraw)
      {
        const int before = p;
        c = _image[loc(x+len,y)].character;
        if (_image[loc(x+len,y)].rendition & RE_EXTENDED_CHAR)
        {
            // sequence of characters
            ushort extendedCharLength = 0;
            const uint* chars = ExtendedCharTable::instance.lookupExtendedChar(c, extendedCharLength);
            if (chars)
            {
              Q_ASSERT(extendedCharLength > 1);
              bufferSize += extendedCharLength - 1;
              unistr.resize(bufferSize);
              for ( int index = 0 ; index < extendedCharLength ; index++ )
              {
                Q_ASSERT( p < bufferSize );
                unistr[p++] = chars[index];
              }
            }
        }
        else
        {
            // single character
            if (c)
            {
                Q_ASSERT( p < bufferSize );
                unistr[p++] = c; //fontMap(c);
            }
        }
        _runColumns.insert(_runColumns.end(), p - before, len);

        len++;
      }
      if (doubleWidth && x+len < _usedColumns)
        len++; // the trailing part of a multi-column character

         unistr.resize(p);

         // Create a text scaling matrix for double width and double height lines.
         QTransform textScale;

         if (y < _lineProperties.size())
         {
            if (_lineProperties[y] & LINE_DOUBLEWIDTH)
                textScale.scale(2,1);

            if (_lineProperties[y] & LINE_DOUBLEHEIGHT)
                textScale.scale(1,2);
         }

         //Apply text scaling matrix.
         paint.setWorldTransform(textScale, true);

         //calculate the area in which the text will be drawn
         QRect textArea = calculateTextArea(tLx, tLy, x, y, len, textScale);

         //paint text fragment
         drawTextFragment(paint,
                          textArea,
                          unistr,
                          &_image[loc(x,y)]);
         _runColumns.clear();

         //reset back to single-width, single-height _lines
         paint.setWorldTransform(textScale.inverted(), true);

         if (y < _lineProperties.size()-1)
         {
            //double-height _lines are represented by two adjacent _lines
            //containing the same characters
            //both _lines will have the LINE_DOUBLEHEIGHT attribute.
            //If the current line has the LINE_DOUBLEHEIGHT attribute,
            //we can therefore skip the next line
            if (_lineProperties[y] & LINE_DOUBLEHEIGHT)
                y++;
         }

        x += len - 1;
    }
  }
}

void TerminalDisplay::blinkEvent()
{
  if (!_allowBlinkingText) return;

  _blinking = !_blinking;

  //TODO:  Optimize to only repaint the areas of the widget
  // where there is blinking text
  // rather than repainting the whole widget.
  update();
}

QRect TerminalDisplay::imageToWidget(const QRect& imageArea) const
{
    QRect result;
    result.setLeft( _leftMargin + _fontWidth * imageArea.left() );
    result.setTop( _topMargin + _fontHeight * imageArea.top() );
    result.setWidth( _fontWidth * imageArea.width() );
    result.setHeight( _fontHeight * imageArea.height() );

    return result;
}

void TerminalDisplay::updateCursor()
{
    QPoint cPos = cursorPosition();
    int cWidth = 1;
    if (_image && _image[ qMin(loc(cPos.x(),cPos.y())+1,_imageSize) ].character == 0)
        cWidth = 2;
    QRect cursorRect = imageToWidget( QRect(cPos,QSize(cWidth,1)) );
    update(cursorRect);
}

void TerminalDisplay::blinkCursorEvent()
{
  _cursorBlinking = !_cursorBlinking;
  updateCursor();
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                                  Resizing                                 */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalDisplay::resizeEvent(QResizeEvent*)
{
  updateImageSize();
  processFilters();
}

void TerminalDisplay::propagateSize()
{
  if (_isFixedSize)
  {
     setSize(_columns, _lines);
     QWidget::setFixedSize(sizeHint());
     parentWidget()->adjustSize();
     parentWidget()->setFixedSize(parentWidget()->sizeHint());
     return;
  }
  if (_image)
     updateImageSize();
}

void TerminalDisplay::updateImageSize()
{
  Character* oldimg = _image;
  int oldlin = _lines;
  int oldcol = _columns;

  makeImage();

  // copy the old image to reduce flicker
  int lines = qMin(oldlin,_lines);
  int columns = qMin(oldcol,_columns);

  if (oldimg)
  {
    for (int line = 0; line < lines; line++)
    {
      memcpy((void*)&_image[_columns*line],
             (void*)&oldimg[oldcol*line],columns*sizeof(Character));
    }
    delete[] oldimg;
  }

  if (_screenWindow)
      _screenWindow->setWindowLines(_lines);

  _resizing = (oldlin!=_lines) || (oldcol!=_columns);

  if ( _resizing )
  {
      showResizeNotification();
    emit changedContentSizeSignal(_contentHeight, _contentWidth); // expose resizeEvent
  }

  _resizing = false;
}

//showEvent and hideEvent are reimplemented here so that it appears to other classes that the
//display has been resized when the display is hidden or shown.
//
//TODO: Perhaps it would be better to have separate signals for show and hide instead of using
//the same signal as the one for a content size change
void TerminalDisplay::showEvent(QShowEvent*)
{
    emit changedContentSizeSignal(_contentHeight,_contentWidth);
}
void TerminalDisplay::hideEvent(QHideEvent*)
{
    emit changedContentSizeSignal(_contentHeight,_contentWidth);
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                                Scrollbar                                  */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalDisplay::scrollBarPositionChanged(int)
{
  if ( !_screenWindow )
      return;

  _screenWindow->scrollTo( _scrollBar->value() );

  // if the thumb has been moved to the bottom of the _scrollBar then set
  // the display to automatically track new output,
  // that is, scroll down automatically
  // to how new _lines as they are added
  const bool atEndOfOutput = (_scrollBar->value() == _scrollBar->maximum());
  _screenWindow->setTrackOutput( atEndOfOutput );

  updateImage();
}

void TerminalDisplay::setScroll(int cursor, int slines)
{
  // update _scrollBar if the range or value has changed,
  // otherwise return
  //
  // setting the range or value of a _scrollBar will always trigger
  // a repaint, so it should be avoided if it is not necessary
  if ( _scrollBar->minimum() == 0                 &&
       _scrollBar->maximum() == (slines - _lines) &&
       _scrollBar->value()   == cursor )
  {
        return;
  }

  disconnect(_scrollBar, SIGNAL(valueChanged(int)), this, SLOT(scrollBarPositionChanged(int)));
  _scrollBar->setRange(0,slines - _lines);
  _scrollBar->setSingleStep(1);
  _scrollBar->setPageStep(_lines);
  _scrollBar->setValue(cursor);
  connect(_scrollBar, SIGNAL(valueChanged(int)), this, SLOT(scrollBarPositionChanged(int)));
}

void TerminalDisplay::scrollToEnd()
{
  disconnect(_scrollBar, SIGNAL(valueChanged(int)), this, SLOT(scrollBarPositionChanged(int)));
  _scrollBar->setValue( _scrollBar->maximum() );
  connect(_scrollBar, SIGNAL(valueChanged(int)), this, SLOT(scrollBarPositionChanged(int)));

  _screenWindow->scrollTo( _scrollBar->value() + 1 );
  _screenWindow->setTrackOutput( _screenWindow->atEndOfOutput() );
}

void TerminalDisplay::setScrollBarPosition(QTermWidget::ScrollBarPosition position)
{
  if (_scrollbarLocation == position)
      return;

  if ( position == QTermWidget::NoScrollBar )
     _scrollBar->hide();
  else
     _scrollBar->show();

  _topMargin = _leftMargin = 1;
  _scrollbarLocation = position;

  propagateSize();
  update();
}

void TerminalDisplay::mousePressEvent(QMouseEvent* ev)
{
  if ( _possibleTripleClick && (ev->button()==Qt::LeftButton) ) {
    mouseTripleClickEvent(ev);
    return;
  }

  if ( !contentsRect().contains(ev->pos()) ) return;

  if ( !_screenWindow ) return;

  int charLine;
  int charColumn;
  getCharacterPosition(ev->pos(),charLine,charColumn);
  QPoint pos = QPoint(charColumn,charLine);

  if ( ev->button() == Qt::LeftButton)
  {
    // Shift+click extends the selection, but only for programs not interested in mouse.
    if (_mouseMarks && (ev->modifiers() & Qt::ShiftModifier)) {
      extendSelection(ev->position().toPoint());
      return;
    }

    _lineSelectionMode = false;
    _wordSelectionMode = false;

    emit isBusySelecting(true); // Keep it steady...
    bool selected = false;

    // The receiver of the testIsSelected() signal will adjust
    // 'selected' accordingly.
    //emit testIsSelected(pos.x(), pos.y(), selected);

    // The user clicked inside selected text
    selected =  _screenWindow->isSelected(pos.x(),pos.y());

    // Drag only when the Control key is hold
    if ((!_ctrlDrag || ev->modifiers() & Qt::ControlModifier) && selected ) {
      dragInfo.state = diPending;
      dragInfo.start = ev->pos();
    }
    else {
      // No reason to ever start a drag event
      dragInfo.state = diNone;

      _preserveLineBreaks = !( ( ev->modifiers() & Qt::ControlModifier ) && !(ev->modifiers() & Qt::AltModifier) );
      _columnSelectionMode = (ev->modifiers() & Qt::AltModifier) && (ev->modifiers() & Qt::ControlModifier);

      if (_mouseMarks || (ev->modifiers() & Qt::ShiftModifier))
      {
         _screenWindow->clearSelection();

        //emit clearSelectionSignal();
        pos.ry() += _scrollBar->value();
        _iPntSel = _pntSel = pos;
        _actSel = 1; // left mouse button pressed but nothing selected yet.

      }
      else
      {
        emit mouseSignal( 0, charColumn + 1, charLine + 1 +_scrollBar->value() -_scrollBar->maximum() , 0);
      }

      Filter::HotSpot *spot = _filterChain->hotSpotAt(charLine, charColumn);
      if (spot && spot->type() == Filter::HotSpot::Link)
          spot->activate(QLatin1String("click-action"));
    }
  }
  else if ( ev->button() == Qt::MiddleButton )
  {
    if ( _mouseMarks || (ev->modifiers() & Qt::ShiftModifier) )
      emitSelection(true,ev->modifiers() & Qt::ControlModifier);
    else
      emit mouseSignal( 1, charColumn +1, charLine +1 +_scrollBar->value() -_scrollBar->maximum() , 0);
  }
  else if ( ev->button() == Qt::RightButton )
  {
    if (_mouseMarks || (ev->modifiers() & Qt::ShiftModifier))
        emit configureRequest(ev->pos());
    else
        emit mouseSignal( 2, charColumn +1, charLine +1 +_scrollBar->value() -_scrollBar->maximum() , 0);
  }
}

QString TerminalDisplay::linkAt(const QPoint &position) const
{
  int charLine, charColumn;
  getCharacterPosition(position,charLine,charColumn);

  Filter::HotSpot* spot = _filterChain->hotSpotAt(charLine,charColumn);
  return spot && spot->type() == Filter::HotSpot::Link ? spot->tooltip() : QString();
}

QList<QAction*> TerminalDisplay::filterActions(const QPoint& position)
{
  int charLine, charColumn;
  getCharacterPosition(position,charLine,charColumn);

  Filter::HotSpot* spot = _filterChain->hotSpotAt(charLine,charColumn);

  return spot ? spot->actions() : QList<QAction*>();
}

void TerminalDisplay::hideStaleMouse() const
{
    if (gs_deadSpot.x() > -1) // we already have a dead spot
        return;
    if (gs_futureDeadSpot.x() < 0) // that's not expected nor gonna end well
        return;
    if (!underMouse()) // we don't care about the mouse
        return;
    if (QApplication::activeWindow() && QApplication::activeWindow() != window()) // some other app window has the focus
        return;
    if (_scrollBar->underMouse()) // the mouse is over the scrollbar
        return;
    gs_deadSpot = gs_futureDeadSpot;
    QApplication::setOverrideCursor(Qt::BlankCursor);
}

void TerminalDisplay::autoHideMouseAfter(int delay)
{
    if (delay > -1 && !_hideMouseTimer)
    {
        _hideMouseTimer = std::make_shared<QTimer>();
        _hideMouseTimer->setSingleShot(true);
    }
    if ((_mouseAutohideDelay < 0) == (delay < 0))
    {
        _mouseAutohideDelay = delay;
        return;
    }
    if (delay > -1)
        connect(_hideMouseTimer.get(), &QTimer::timeout, this, &TerminalDisplay::hideStaleMouse);
    else if (_hideMouseTimer)
        disconnect(_hideMouseTimer.get(), &QTimer::timeout, this, &TerminalDisplay::hideStaleMouse);
    _mouseAutohideDelay = delay;
}

void TerminalDisplay::mouseMoveEvent(QMouseEvent* ev)
{
  // unclutter
  if (_mouseAutohideDelay > -1) {
      if (gs_deadSpot.x() > -1 && (ev->pos() - gs_deadSpot).manhattanLength() > 8)
      {
        gs_deadSpot = QPoint(-1,-1);
        QApplication::restoreOverrideCursor();
      }
      gs_futureDeadSpot = ev->position().toPoint();
      Q_ASSERT(_hideMouseTimer);
      _hideMouseTimer->start(_mouseAutohideDelay);
  }

  int charLine = 0;
  int charColumn = 0;
  int leftMargin = _leftBaseMargin
                   + ((_scrollbarLocation == QTermWidget::ScrollBarLeft
                       && !_scrollBar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, _scrollBar))
                      ? _scrollBar->width() : 0);

  getCharacterPosition(ev->position().toPoint(),charLine,charColumn);

  // handle filters
  // change link hot-spot appearance on mouse-over
  Filter::HotSpot* spot = _filterChain->hotSpotAt(charLine,charColumn);
  if ( spot && spot->type() == Filter::HotSpot::Link)
  {
    QRegion previousHotspotArea = _mouseOverHotspotArea;
    _mouseOverHotspotArea = QRegion();
    QRect r;
    if (spot->startLine()==spot->endLine()) {
        r.setCoords( spot->startColumn()*_fontWidth + leftMargin,
                     spot->startLine()*_fontHeight + _topBaseMargin,
                     spot->endColumn()*_fontWidth + leftMargin,
                     (spot->endLine()+1)*_fontHeight - 1 + _topBaseMargin );
        _mouseOverHotspotArea |= r;
    } else {
        r.setCoords( spot->startColumn()*_fontWidth + leftMargin,
                     spot->startLine()*_fontHeight + _topBaseMargin,
                     _columns*_fontWidth - 1 + leftMargin,
                     (spot->startLine()+1)*_fontHeight + _topBaseMargin );
        _mouseOverHotspotArea |= r;
        for ( int line = spot->startLine()+1 ; line < spot->endLine() ; line++ ) {
            r.setCoords( 0*_fontWidth + leftMargin,
                         line*_fontHeight + _topBaseMargin,
                         _columns*_fontWidth + leftMargin,
                         (line+1)*_fontHeight + _topBaseMargin );
            _mouseOverHotspotArea |= r;
        }
        r.setCoords( 0*_fontWidth + leftMargin,
                     spot->endLine()*_fontHeight + _topBaseMargin,
                     spot->endColumn()*_fontWidth + leftMargin,
                     (spot->endLine()+1)*_fontHeight + _topBaseMargin );
        _mouseOverHotspotArea |= r;
    }

    update( _mouseOverHotspotArea | previousHotspotArea );

    if (_linkTooltipsEnabled) {
        const QString tip = spot->tooltip();
        const QPoint globalPos = ev->globalPosition().toPoint();
        if (tip.isEmpty()) {
            clearLinkTooltip();
        } else if (tip == _pendingLinkTooltip) {
            // Still on the same link: keep the pending position up to date.
            _pendingLinkTooltipPos = globalPos;
            if (QToolTip::isVisible())
                QToolTip::showText(globalPos, tip, this);
        } else {
            // New link under the cursor: wait before showing (intentional hover).
            _pendingLinkTooltip = tip;
            _pendingLinkTooltipPos = globalPos;
            QToolTip::hideText();
            // Snappier than the desktop default (~700ms), but still long enough
            // that fast mouse sweeps over links do not pop a tip.
            int delay = style()->styleHint(QStyle::SH_ToolTip_WakeUpDelay, nullptr, this);
            if (delay < 0)
                delay = 400;
            else
                delay = qMin(delay, 400);
            _linkTooltipTimer->start(delay);
        }
    }
  }
  else if ( !_mouseOverHotspotArea.isEmpty() )
  {
        update( _mouseOverHotspotArea );
        // set hotspot area to an invalid rectangle
        _mouseOverHotspotArea = QRegion();
        clearLinkTooltip();
  } else {
        clearLinkTooltip();
  }

  // for auto-hiding the cursor, we need mouseTracking
  if (ev->buttons() == Qt::NoButton ) return;

  // if the terminal is interested in mouse movements
  // then emit a mouse movement signal, unless the shift
  // key is being held down, which overrides this.
  if (!_mouseMarks && !(ev->modifiers() & Qt::ShiftModifier))
  {
    int button = 3;
    if (ev->buttons() & Qt::LeftButton)
        button = 0;
    if (ev->buttons() & Qt::MiddleButton)
        button = 1;
    if (ev->buttons() & Qt::RightButton)
        button = 2;


        emit mouseSignal( button,
                        charColumn + 1,
                        charLine + 1 +_scrollBar->value() -_scrollBar->maximum(),
             1 );

    return;
  }

  if (dragInfo.state == diPending)
  {
    // we had a mouse down, but haven't confirmed a drag yet
    // if the mouse has moved sufficiently, we will confirm

//   int distance = KGlobalSettings::dndEventDelay();
   int distance = QApplication::startDragDistance();
   if ( ev->position().x() > dragInfo.start.x() + distance || ev->position().x() < dragInfo.start.x() - distance ||
        ev->position().y() > dragInfo.start.y() + distance || ev->position().y() < dragInfo.start.y() - distance)
   {
      // we've left the drag square, we can start a real drag operation now
      emit isBusySelecting(false); // Ok.. we can breath again.

       _screenWindow->clearSelection();
      doDrag();
    }
    return;
  }
  else if (dragInfo.state == diDragging)
  {
    // this isn't technically needed because mouseMoveEvent is suppressed during
    // Qt drag operations, replaced by dragMoveEvent
    return;
  }

  if (_actSel == 0) return;

 // don't extend selection while pasting
  if (ev->buttons() & Qt::MiddleButton) return;

  extendSelection(ev->position().toPoint());
}

void TerminalDisplay::extendSelection( const QPoint& position )
{
  QPoint pos = position;

  if ( !_screenWindow )
      return;

  //if ( !contentsRect().contains(ev->pos()) ) return;
  QPoint tL  = contentsRect().topLeft();
  int    tLx = tL.x();
  int    tLy = tL.y();
  int    scroll = _scrollBar->value();

  // we're in the process of moving the mouse with the left button pressed
  // the mouse cursor will kept caught within the bounds of the text in
  // this widget.

  int linesBeyondWidget = 0;

  QRect textBounds(tLx + _leftMargin,
                     tLy + _topMargin,
                   _usedColumns*_fontWidth-1,
                   _usedLines*_fontHeight-1);

  // Adjust position within text area bounds.
  QPoint oldpos = pos;

  pos.setX( qBound(textBounds.left(),pos.x(),textBounds.right()) );
  pos.setY( qBound(textBounds.top(),pos.y(),textBounds.bottom()) );

  if ( oldpos.y() > textBounds.bottom() )
  {
      linesBeyondWidget = (oldpos.y()-textBounds.bottom()) / _fontHeight;
    _scrollBar->setValue(_scrollBar->value()+linesBeyondWidget+1); // scrollforward
  }
  if ( oldpos.y() < textBounds.top() )
  {
      linesBeyondWidget = (textBounds.top()-oldpos.y()) / _fontHeight;
    _scrollBar->setValue(_scrollBar->value()-linesBeyondWidget-1); // history
  }

  int charColumn = 0;
  int charLine = 0;
  getCharacterPosition(pos,charLine,charColumn);

  QPoint here = QPoint(charColumn,charLine); //QPoint((pos.x()-tLx-_leftMargin+(_fontWidth/2))/_fontWidth,(pos.y()-tLy-_topMargin)/_fontHeight);
  QPoint ohere;
  QPoint _iPntSelCorr = _iPntSel;
  _iPntSelCorr.ry() -= _scrollBar->value();
  QPoint _pntSelCorr = _pntSel;
  _pntSelCorr.ry() -= _scrollBar->value();
  bool swapping = false;

  if ( _wordSelectionMode )
  {
    // Extend to word boundaries
    bool left_not_right = ( here.y() < _iPntSelCorr.y() ||
       ( here.y() == _iPntSelCorr.y() && here.x() < _iPntSelCorr.x() ) );
    bool old_left_not_right = ( _pntSelCorr.y() < _iPntSelCorr.y() ||
       ( _pntSelCorr.y() == _iPntSelCorr.y() && _pntSelCorr.x() < _iPntSelCorr.x() ) );
    swapping = left_not_right != old_left_not_right;

    // Find left (left_not_right ? from here : from start of word)
    QPoint left = left_not_right ? here : _iPntSelCorr;
    // Find left (left_not_right ? from end of word : from here)
    QPoint right = left_not_right ? _iPntSelCorr : here;

    left = findWordStart(left);
    right = findWordEnd(right);

    // Pick which is start (ohere) and which is extension (here)
    if ( left_not_right )
    {
      here = left; ohere = right;
    }
    else
    {
      here = right; ohere = left;
    }
    ohere.rx()++;
  }

  if ( _lineSelectionMode )
  {
    // Extend to complete line
    bool above_not_below = ( here.y() < _iPntSelCorr.y() );
    if ( above_not_below )
    {
      ohere = findLineEnd(_iPntSelCorr);
      here = findLineStart(here);
    }
    else
    {
      ohere = findLineStart(_iPntSelCorr);
      here = findLineEnd(here);
    }

    swapping = !(_tripleSelBegin == ohere);
    _tripleSelBegin = ohere;

    ohere.rx()++;
  }

  int offset = 0;
  if ( !_wordSelectionMode && !_lineSelectionMode )
  {
    bool left_not_right = ( here.y() < _iPntSelCorr.y() ||
       ( here.y() == _iPntSelCorr.y() && here.x() < _iPntSelCorr.x() ) );
    bool old_left_not_right = ( _pntSelCorr.y() < _iPntSelCorr.y() ||
       ( _pntSelCorr.y() == _iPntSelCorr.y() && _pntSelCorr.x() < _iPntSelCorr.x() ) );
    swapping = left_not_right != old_left_not_right;

    // Find left (left_not_right ? from here : from start)
    QPoint left = left_not_right ? here : _iPntSelCorr;
    // Find right (left_not_right ? from start : from here)
    QPoint right = left_not_right ? _iPntSelCorr : here;

    // Pick which is start (ohere) and which is extension (here)
    if ( left_not_right )
    {
      here = left; ohere = right; offset = 0;
    }
    else
    {
      here = right; ohere = left; offset = -1;
    }
  }

  if ((here == _pntSelCorr) && (scroll == _scrollBar->value())) return; // not moved

  if (here == ohere) return; // It's not left, it's not right.

  if ( _actSel < 2 || swapping )
  {
    if ( _columnSelectionMode && !_lineSelectionMode && !_wordSelectionMode )
    {
        _screenWindow->setSelectionStart( ohere.x() , ohere.y() , true );
    }
    else
    {
        _screenWindow->setSelectionStart( ohere.x()-1-offset , ohere.y() , false );
    }
  }

  _actSel = 2; // within selection
  _pntSel = here;
  _pntSel.ry() += _scrollBar->value();

  if ( _columnSelectionMode && !_lineSelectionMode && !_wordSelectionMode )
  {
     _screenWindow->setSelectionEnd( here.x() , here.y() );
  }
  else
  {
     _screenWindow->setSelectionEnd( here.x()+offset , here.y() );
  }
}

void TerminalDisplay::mouseReleaseEvent(QMouseEvent* ev)
{
    if ( !_screenWindow )
        return;

    int charLine;
    int charColumn;
    getCharacterPosition(ev->pos(),charLine,charColumn);

  if ( ev->button() == Qt::LeftButton)
  {
    emit isBusySelecting(false);
    if(dragInfo.state == diPending)
    {
      // We had a drag event pending but never confirmed.  Kill selection
       _screenWindow->clearSelection();
      //emit clearSelectionSignal();
    }
    else
    {
      if ( _actSel > 1 )
      {
          setSelection(  _screenWindow->selectedText(_preserveLineBreaks)  );
      }

      _actSel = 0;

      //FIXME: emits a release event even if the mouse is
      //       outside the range. The procedure used in `mouseMoveEvent'
      //       applies here, too.

      if (!_mouseMarks && !(ev->modifiers() & Qt::ShiftModifier))
        emit mouseSignal( 0,
                        charColumn + 1,
                        charLine + 1 +_scrollBar->value() -_scrollBar->maximum() , 2);
    }
    dragInfo.state = diNone;
  }


  if ( !_mouseMarks &&
       ((ev->button() == Qt::RightButton && !(ev->modifiers() & Qt::ShiftModifier))
                        || ev->button() == Qt::MiddleButton) )
  {
    emit mouseSignal( ev->button() == Qt::MiddleButton ? 1 : 2,
                      charColumn + 1,
                      charLine + 1 +_scrollBar->value() -_scrollBar->maximum() ,
                      2);
  }
}

void TerminalDisplay::getCharacterPosition(const QPointF& widgetPoint,int& line,int& column) const
{
    line = (widgetPoint.y()-contentsRect().top()-_topMargin) / _fontHeight;
    if (line < 0)
        line = 0;
    if (line >= _usedLines)
        line = _usedLines - 1;

    int x = widgetPoint.x() + _fontWidth / 2.0 - contentsRect().left() - _leftMargin;
    column = x / _fontWidth;

    if ( column < 0 )
        column = 0;

    // the column value returned can be equal to _usedColumns, which
    // is the position just after the last character displayed in a line.
    //
    // this is required so that the user can select characters in the right-most
    // column (or left-most for right-to-left input)
    if ( column > _usedColumns )
        column = _usedColumns;
}

void TerminalDisplay::updateFilters()
{
    if ( !_screenWindow )
        return;

    processFilters();
}

void TerminalDisplay::updateLineProperties()
{
    if ( !_screenWindow )
        return;

    _lineProperties = _screenWindow->getLineProperties();
}

void TerminalDisplay::mouseDoubleClickEvent(QMouseEvent* ev)
{
  if ( ev->button() != Qt::LeftButton) return;
  if ( !_screenWindow ) return;

  int charLine = 0;
  int charColumn = 0;

  getCharacterPosition(ev->pos(),charLine,charColumn);

  QPoint pos(charColumn,charLine);

  // pass on double click as two clicks.
  if (!_mouseMarks && !(ev->modifiers() & Qt::ShiftModifier))
  {
    // Send just _ONE_ click event, since the first click of the double click
    // was already sent by the click handler
    emit mouseSignal( 0,
                      pos.x()+1,
                      pos.y()+1 +_scrollBar->value() -_scrollBar->maximum(),
                      0 ); // left button
    return;
  }

  _screenWindow->clearSelection();
  _iPntSel = pos;
  _iPntSel.ry() += _scrollBar->value();

  _wordSelectionMode = true;
  _actSel = 2; // within selection

  // find word boundaries...
  const QPoint bgnSel = findWordStart(pos);
  const QPoint endSel = findWordEnd(pos);

  _screenWindow->setSelectionStart( bgnSel.x() , bgnSel.y() , false );
  _screenWindow->setSelectionEnd( endSel.x() , endSel.y() );

  setSelection( _screenWindow->selectedText(_preserveLineBreaks) );

  _possibleTripleClick=true;

  QTimer::singleShot(QApplication::doubleClickInterval(),this,
                     SLOT(tripleClickTimeout()));
}

// Moving left/up from the line containing pnt, return the starting offset
// point which the given line is continuously wrapped.
// (top left corner = 0,0; previous line not visible = 0,-1)
QPoint TerminalDisplay::findLineStart(const QPoint &pnt)
{
    const int visibleScreenLines = _lineProperties.size();
    const int topVisibleLine = _screenWindow->currentLine();
    Screen *screen = _screenWindow->screen();
    int line = pnt.y();
    int lineInHistory = line + topVisibleLine;

    QVector<LineProperty> lineProperties = _lineProperties;

    while (lineInHistory > 0) {
        for (; line > 0; line--, lineInHistory--) {
            // Does previous line wrap around?
            if ((lineProperties[line - 1] & LINE_WRAPPED) == 0) {
                return {0, lineInHistory - topVisibleLine};
            }
        }

        if (lineInHistory < 1) {
            break;
        }

        // _lineProperties is only for the visible screen, so grab new data
        int newRegionStart = qMax(0, lineInHistory - visibleScreenLines);
        lineProperties = screen->getLineProperties(newRegionStart, lineInHistory - 1);
        line = lineInHistory - newRegionStart;
    }
    return {0, lineInHistory - topVisibleLine};
}

// Moving right/down from the line containing pnt, return the ending offset
// point which the given line is continuously wrapped.
QPoint TerminalDisplay::findLineEnd(const QPoint &pnt)
{
    const int visibleScreenLines = _lineProperties.size();
    const int topVisibleLine = _screenWindow->currentLine();
    const int maxY = _screenWindow->lineCount() - 1;
    Screen *screen = _screenWindow->screen();
    int line = pnt.y();
    int lineInHistory = line + topVisibleLine;

    QVector<LineProperty> lineProperties = _lineProperties;

    while (lineInHistory < maxY) {
        for (; line < lineProperties.count() && lineInHistory < maxY; line++, lineInHistory++) {
            // Does current line wrap around?
            if ((lineProperties[line] & LINE_WRAPPED) == 0) {
                return {_columns - 1, lineInHistory - topVisibleLine};
            }
        }

        line = 0;
        lineProperties = screen->getLineProperties(lineInHistory, qMin(lineInHistory + visibleScreenLines, maxY));
    }
    return {_columns - 1, lineInHistory - topVisibleLine};
}

QPoint TerminalDisplay::findWordStart(const QPoint &pnt)
{
    const int regSize = qMax(_screenWindow->windowLines(), 10);
    const int firstVisibleLine = _screenWindow->currentLine();
    Screen *screen = _screenWindow->screen();
    Character *image = _image;
    Character *tmp_image = nullptr;
    int imgLine = pnt.y();
    int x = pnt.x();
    int y = imgLine + firstVisibleLine;
    QVector<LineProperty> lineProperties = _lineProperties;
    const int imageSize = regSize * _columns;

    if (imgLine < 0 || imgLine >= _usedLines) {
        // Starting point outside the visible window, fetch it from Screen.
        int newRegStart = qMax(0, y - regSize + 1);
        int newRegEnd = qMin(y, screen->getHistLines() + screen->getLines() - 1);
        lineProperties = screen->getLineProperties(newRegStart, newRegEnd);
        imgLine = y - newRegStart;
        tmp_image = new Character[imageSize];
        image = tmp_image;
        screen->getImage(tmp_image, imageSize, newRegStart, newRegEnd);
    }

    int imgLoc = loc(x, imgLine);
    const QChar selClass = charClass(image[imgLoc]);

    while (true) {
        for (;; imgLoc--, x--) {
            if (imgLoc < 1) {
                // no more chars in this region
                break;
            }
            if (x > 0) {
                // has previous char on this line
                if (charClass(image[imgLoc - 1]) == selClass) {
                    continue;
                }
                goto out;
            } else if (imgLine > 0) {
                // not the first line in the session
                if ((lineProperties[imgLine - 1] & LINE_WRAPPED) != 0) {
                    // have continuation on prev line
                    if (charClass(image[imgLoc - 1]) == selClass) {
                        x = _columns;
                        imgLine--;
                        y--;
                        continue;
                    }
                }
                goto out;
            } else if (y > 0) {
                // want more data, but need to fetch new region
                break;
            } else {
                goto out;
            }
        }
        if (y <= 0) {
            // No more data
            goto out;
        }
        int newRegStart = qMax(0, y - regSize + 1);
        lineProperties = screen->getLineProperties(newRegStart, y - 1);
        imgLine = y - newRegStart;

        delete[] tmp_image;
        tmp_image = new Character[imageSize];
        image = tmp_image;

        screen->getImage(tmp_image, imageSize, newRegStart, y - 1);
        imgLoc = loc(x, imgLine);
        if (imgLoc < 1) {
            // Reached the start of the session
            break;
        }
    }
out:
    delete[] tmp_image;
    return {x, y - firstVisibleLine};
}

QPoint TerminalDisplay::findWordEnd(const QPoint &pnt)
{
    const int regSize = qMax(_screenWindow->windowLines(), 10);
    const int firstVisibleLine = _screenWindow->currentLine();
    int imgLine = pnt.y();
    int x = pnt.x();
    int y = imgLine + firstVisibleLine;
    QVector<LineProperty> lineProperties = _lineProperties;
    Screen *screen = _screenWindow->screen();
    Character *image = _image;
    Character *tmp_image = nullptr;
    const int imageSize = regSize * _columns;
    const int maxY = _screenWindow->lineCount() - 1;
    const int maxX = _columns - 1;

    if (imgLine < 0 || imgLine >= _usedLines) {
        // Starting point outside the visible window, fetch it from Screen.
        int newRegStart = qMax(0, y - regSize + 1);
        int newRegEnd = qMin(y, screen->getHistLines() + screen->getLines() - 1);
        lineProperties = screen->getLineProperties(newRegStart, newRegEnd);
        imgLine = y - newRegStart;
        tmp_image = new Character[imageSize];
        image = tmp_image;
        screen->getImage(tmp_image, imageSize, newRegStart, newRegEnd);
    }

    int imgLoc = loc(x, imgLine);
    const QChar selClass = charClass(image[imgLoc]);

    while (true) {
        const int lineCount = lineProperties.count();
        for (;; imgLoc++, x++) {
            if (x < maxX) {
                if (charClass(image[imgLoc + 1]) == selClass &&
                    // A colon right before whitespace is never part of a word
                    !(image[imgLoc + 1].character == ':' &&
                      charClass(image[imgLoc + 2]) == QLatin1Char(' ')))
                {
                    continue;
                }
                goto out;
            } else if (imgLine < lineCount - 1) {
                if (((lineProperties[imgLine] & LINE_WRAPPED) != 0) &&
                    charClass(image[imgLoc + 1]) == selClass &&
                    // A colon right before whitespace is never part of a word
                    !(image[imgLoc + 1].character == ':' &&
                      charClass(image[imgLoc + 2]) == QLatin1Char(' ')))
                {
                    x = -1;
                    imgLine++;
                    y++;
                    continue;
                }
                goto out;
            } else if (y < maxY) {
                if (imgLine < lineCount &&
                    ((lineProperties[imgLine] & LINE_WRAPPED) == 0))
                {
                    goto out;
                }
                break;
            } else {
                goto out;
            }
        }
        int newRegEnd = qMin(y + regSize - 1, maxY);
        lineProperties = screen->getLineProperties(y, newRegEnd);
        imgLine = 0;
        if (tmp_image == nullptr) {
            tmp_image = new Character[imageSize];
            image = tmp_image;
        }
        screen->getImage(tmp_image, imageSize, y, newRegEnd);
        x--;
        imgLoc = loc(x, imgLine);
    }
out:
    y -= firstVisibleLine;
    // In word selection mode don't select @ (64) if at end of word.
    if (((image[imgLoc].rendition & RE_EXTENDED_CHAR) == 0) &&
        (image[imgLoc].character == '@') &&
        (y > pnt.y() || x > pnt.x()))
    {
        if (x > 0) {
            x--;
        } else {
            y--;
        }
    }
    delete[] tmp_image;

    return {x, y};
}

void TerminalDisplay::wheelEvent( QWheelEvent* ev )
{
  if (ev->angleDelta().y() == 0)
    return;

  // if the terminal program is not interested in mouse events, the wheel
  // always scrolls the view itself - never send simulated Up/Down key
  // presses (lvdterm patch: upstream did this "for the benefit of
  // programs such as less" whenever _scrollBar->maximum() was 0, but that
  // is also the state of a perfectly ordinary shell prompt with less than
  // a full screen of output - e.g. right after an SSH login - where
  // readline binds Up/Down to command history, so wheel-scrolling there
  // silently overwrote the prompt with a previous command. See
  // VENDORING.md ("wheelEvent() no longer sends synthetic Up/Down keys").
  if ( _mouseMarks )
  {
    _scrollBar->event(ev);
  }
  else
  {
    // terminal program wants notification of mouse activity

    int charLine;
    int charColumn;
    getCharacterPosition( ev->position() , charLine , charColumn );

    emit mouseSignal( ev->angleDelta().y() > 0 ? 4 : 5,
                      charColumn + 1,
                      charLine + 1 +_scrollBar->value() -_scrollBar->maximum() ,
                      0);
  }
}

void TerminalDisplay::tripleClickTimeout()
{
  _possibleTripleClick=false;
}

void TerminalDisplay::mouseTripleClickEvent(QMouseEvent* ev)
{
  if ( !_screenWindow ) return;

  int charLine;
  int charColumn;
  getCharacterPosition(ev->pos(),charLine,charColumn);
  _iPntSel = QPoint(charColumn,charLine);

  _screenWindow->clearSelection();

  _lineSelectionMode = true;
  _wordSelectionMode = false;

  _actSel = 2; // within selection
  emit isBusySelecting(true); // Keep it steady...

  if (_tripleClickMode == SelectForwardsFromCursor) {
    _tripleSelBegin = findWordStart( _iPntSel );
    _screenWindow->setSelectionStart( _tripleSelBegin.x() , _tripleSelBegin.y() , false );
  }
  else if (_tripleClickMode == SelectWholeLine) {
    _tripleSelBegin = findLineStart( _iPntSel );
    _screenWindow->setSelectionStart( 0 , _tripleSelBegin.y() , false );
  }

  _iPntSel = findLineEnd( _iPntSel );
  _screenWindow->setSelectionEnd( _iPntSel.x() , _iPntSel.y() );

  setSelection(_screenWindow->selectedText(_preserveLineBreaks));

  _iPntSel.ry() += _scrollBar->value();
}


bool TerminalDisplay::focusNextPrevChild( bool next )
{
  if (next)
    return false; // This disables changing the active part in konqueror
                  // when pressing Tab
  return QWidget::focusNextPrevChild( next );
}


QChar TerminalDisplay::charClass(const Character &ch) const
{
    if (ch.rendition & RE_EXTENDED_CHAR)
    {
        ushort extendedCharLength = 0;
        const uint* chars = ExtendedCharTable::instance.lookupExtendedChar(ch.character, extendedCharLength);
        if (chars && extendedCharLength > 0)
        {
            std::u32string str;
            for (ushort nchar = 0; nchar < extendedCharLength; nchar++)
            {
                str.push_back(chars[nchar]);
            }
            const QString s = QString::fromStdU32String(str);
            if (_wordCharacters.contains(s, Qt::CaseInsensitive))
                return QLatin1Char('a');
            bool allLetterOrNumber = true;
            for (int i = 0; allLetterOrNumber && i < s.size(); ++i)
                allLetterOrNumber = s.at(i).isLetterOrNumber();
            return allLetterOrNumber ? QLatin1Char('a') : s.at(0);
        }
        return QChar(0);
    }
    else
    {
        const char32_t c = ch.character;
        if (QChar::isSpace(c))
            return QLatin1Char(' ');
        if (c > 0xFFFF) // beyond what a QChar holds: letters are word characters, the rest one class of its own
            return QChar::isLetterOrNumber(c) ? QChar(QLatin1Char('a')) : QChar(char16_t(0xFFFF));
        const QChar qch{char16_t(c)};
        if (qch.isLetterOrNumber() || _wordCharacters.contains(qch, Qt::CaseInsensitive ))
            return QLatin1Char('a');
        return qch;
    }
}

void TerminalDisplay::setWordCharacters(const QString& wc)
{
    _wordCharacters = wc;
}

void TerminalDisplay::setUsesMouse(bool on)
{
    if (_mouseMarks != on) {
        _mouseMarks = on;
        setCursor( _mouseMarks ? Qt::IBeamCursor : Qt::ArrowCursor );
        emit usesMouseChanged();
    }
}
bool TerminalDisplay::usesMouse() const
{
    return _mouseMarks;
}

void TerminalDisplay::setBracketedPasteMode(bool on)
{
    _bracketedPasteMode = on;
}
bool TerminalDisplay::bracketedPasteMode() const
{
    return _bracketedPasteMode;
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                               Clipboard                                   */
/*                                                                           */
/* ------------------------------------------------------------------------- */

#undef KeyPress

void TerminalDisplay::emitSelection(bool useXselection,bool appendReturn)
{
  if ( !_screenWindow )
      return;

  // Paste Clipboard by simulating keypress events
  QString text = QApplication::clipboard()->text(useXselection ? QClipboard::Selection :
                                                                 QClipboard::Clipboard);
  if ( ! text.isEmpty() )
  {
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    text.replace(QLatin1Char('\n'), QLatin1Char('\r'));

    if (_trimPastedTrailingNewlines) {
        static const QRegularExpression regexp{u"\\r+$"_s};
        text.replace(regexp, QString());
    }

    if (_confirmMultilinePaste && text.contains(QLatin1Char('\r'))) {
        if (!multilineConfirmation(text)) {
            return;
        }
    }

    bracketText(text);

    // appendReturn is intentionally handled _after_ enclosing texts with brackets as
    // that feature is used to allow execution of commands immediately after paste.
    // Ref: https://bugs.kde.org/show_bug.cgi?id=16179
    // Ref: https://github.com/KDE/konsole/commit/83d365f2ebfe2e659c1e857a2f5f247c556ab571
    if(appendReturn) {
        text.append(QLatin1Char('\r'));
    }

    QKeyEvent e(QEvent::KeyPress, 0, Qt::NoModifier, text);
    emit keyPressedSignal(&e, true); // expose as a big fat keypress event

    _screenWindow->clearSelection();

    switch(mMotionAfterPasting)
    {
    case MoveStartScreenWindow:
        // Temporarily stop tracking output, or pasting contents triggers
        // ScreenWindow::notifyOutputChanged() and the latter scrolls the
        // terminal to the last line. It will be re-enabled when needed
        // (e.g., scrolling to the last line).
        _screenWindow->setTrackOutput(false);
        _screenWindow->scrollTo(0);
        break;
    case MoveEndScreenWindow:
        scrollToEnd();
        break;
    case NoMoveScreenWindow:
        break;
    }
  }
}

void TerminalDisplay::bracketText(QString& text) const
{
    if (bracketedPasteMode() && !_disabledBracketedPasteMode)
    {
        text.prepend(QLatin1String("\033[200~"));
        text.append(QLatin1String("\033[201~"));
    }
}

bool TerminalDisplay::multilineConfirmation(const QString& text)
{
    QMessageBox confirmation(this);
    confirmation.setWindowTitle(tr("Paste Several Lines"));
    // lvdterm: say how much is about to be typed into the terminal
    confirmation.setText(tr("Paste %1 lines of text into the terminal?").arg(text.count(QLatin1Char('\r')) + 1));
    confirmation.setDetailedText(text);
    confirmation.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
    // Click "Show details..." to show those by default
    const auto buttons = confirmation.buttons();
    for( QAbstractButton * btn : buttons ) {
        if (confirmation.buttonRole(btn) == QMessageBox::ActionRole && btn->text() == QMessageBox::tr("Show Details...")) {
            Q_EMIT btn->clicked();
            break;
        }
    }
    confirmation.setDefaultButton(QMessageBox::Yes);
    confirmation.exec();
    if (confirmation.standardButton(confirmation.clickedButton()) != QMessageBox::Yes) {
        return false;
    }
    return true;
}

void TerminalDisplay::setSelection(const QString& t)
{
    if (QApplication::clipboard()->supportsSelection())
    {
        QApplication::clipboard()->setText(t, QClipboard::Selection);
    }
}

void TerminalDisplay::copyClipboard()
{
  if ( !_screenWindow )
      return;

  QString text = _screenWindow->selectedText(_preserveLineBreaks);
  if (!text.isEmpty())
    QApplication::clipboard()->setText(text);
}

void TerminalDisplay::pasteClipboard()
{
  emitSelection(false,false);
}

void TerminalDisplay::pasteSelection()
{
  emitSelection(true,false);
}


void TerminalDisplay::setConfirmMultilinePaste(bool confirmMultilinePaste) {
    _confirmMultilinePaste = confirmMultilinePaste;
}

void TerminalDisplay::setTrimPastedTrailingNewlines(bool trimPastedTrailingNewlines) {
    _trimPastedTrailingNewlines = trimPastedTrailingNewlines;
}

void TerminalDisplay::setLinkTooltipsEnabled(bool enabled)
{
    _linkTooltipsEnabled = enabled;
    if (!enabled)
        clearLinkTooltip();
}

bool TerminalDisplay::linkTooltipsEnabled() const
{
    return _linkTooltipsEnabled;
}

void TerminalDisplay::clearLinkTooltip()
{
    if (_linkTooltipTimer)
        _linkTooltipTimer->stop();
    _pendingLinkTooltip.clear();
    QToolTip::hideText();
}

void TerminalDisplay::showPendingLinkTooltip()
{
    if (!_linkTooltipsEnabled || _pendingLinkTooltip.isEmpty())
        return;
    QToolTip::showText(_pendingLinkTooltipPos, _pendingLinkTooltip, this);
}

/* ------------------------------------------------------------------------- */
/*                                                                           */
/*                                Keyboard                                   */
/*                                                                           */
/* ------------------------------------------------------------------------- */

void TerminalDisplay::setFlowControlWarningEnabled( bool enable )
{
    _flowControlWarningEnabled = enable;

    // if the dialog is currently visible and the flow control warning has
    // been disabled then hide the dialog
    if (!enable)
        outputSuspended(false);
}

void TerminalDisplay::setMotionAfterPasting(MotionAfterPasting action)
{
    mMotionAfterPasting = action;
}

int TerminalDisplay::motionAfterPasting()
{
    return mMotionAfterPasting;
}

void TerminalDisplay::keyPressEvent( QKeyEvent* event )
{
    _actSel=0; // Key stroke implies a screen update, so TerminalDisplay won't
              // know where the current selection is.

    if (_hasBlinkingCursor)
    {
      // see TerminalDisplay::setBlinkingCursor
      _blinkCursorTimer->start(std::max(QApplication::cursorFlashTime(), 1000) / 2);
      if (_cursorBlinking)
        blinkCursorEvent();
      else
        _cursorBlinking = false;
    }

    emit keyPressedSignal(event, false);

    event->accept();
}

void TerminalDisplay::inputMethodEvent( QInputMethodEvent* event )
{
    QKeyEvent keyEvent(QEvent::KeyPress,0,Qt::NoModifier,event->commitString());
    emit keyPressedSignal(&keyEvent, false);

    _inputMethodData.preeditString = event->preeditString().toStdU32String();
    update(preeditRect() | _inputMethodData.previousPreeditRect);

    event->accept();
}
QVariant TerminalDisplay::inputMethodQuery( Qt::InputMethodQuery query ) const
{
    const QPoint cursorPos = _screenWindow ? _screenWindow->cursorPosition() : QPoint(0,0);
    switch ( query )
    {
        case Qt::ImCursorRectangle:
                return imageToWidget(QRect(cursorPos.x(),cursorPos.y(),1,1));
            break;
        case Qt::ImFont:
                return font();
            break;
        case Qt::ImCursorPosition:
                // return the cursor position within the current line
                return cursorPos.x();
            break;
        case Qt::ImSurroundingText:
            {
                // return the text from the current line
                QString lineText;
                QTextStream stream(&lineText);
                PlainTextDecoder decoder;
                decoder.begin(&stream);
                decoder.decodeLine(&_image[loc(0,cursorPos.y())],_usedColumns,0);
                decoder.end();
                return lineText;
            }
            break;
        case Qt::ImCurrentSelection:
                return QString();
            break;
        default:
            break;
    }

    return QVariant();
}

bool TerminalDisplay::handleShortcutOverrideEvent(QKeyEvent* keyEvent)
{
    int modifiers = keyEvent->modifiers();

    //  When a possible shortcut combination is pressed,
    //  emit the overrideShortcutCheck() signal to allow the host
    //  to decide whether the terminal should override it or not.
    if (modifiers != Qt::NoModifier)
    {
        int modifierCount = 0;
        unsigned int currentModifier = Qt::ShiftModifier;

        while (currentModifier <= Qt::KeypadModifier)
        {
            if (modifiers & currentModifier)
                modifierCount++;
            currentModifier <<= 1;
        }
        if (modifierCount < 2)
        {
            bool override = false;
            emit overrideShortcutCheck(keyEvent,override);
            if (override)
            {
                keyEvent->accept();
                return true;
            }
        }
    }

    // Override any of the following shortcuts because
    // they are needed by the terminal
    int keyCode = keyEvent->key() | modifiers;
    switch ( keyCode )
    {
      // list is taken from the QLineEdit::event() code
      case Qt::Key_Tab:
      case Qt::Key_Delete:
      case Qt::Key_Home:
      case Qt::Key_End:
      case Qt::Key_Backspace:
      case Qt::Key_Left:
      case Qt::Key_Right:
      case Qt::Key_Escape:
        keyEvent->accept();
        return true;
    }
    return false;
}

bool TerminalDisplay::event(QEvent* event)
{
  bool eventHandled = false;
  switch (event->type())
  {
    case QEvent::ShortcutOverride:
        eventHandled = handleShortcutOverrideEvent((QKeyEvent*)event);
        break;
    case QEvent::PaletteChange:
    case QEvent::ApplicationPaletteChange:
        _scrollBar->setPalette( QApplication::palette() );
        break;
    default:
        break;
  }
  return eventHandled ? true : QWidget::event(event);
}

void TerminalDisplay::setBellMode(int mode)
{
  _bellMode=mode;
}

void TerminalDisplay::enableBell()
{
    _allowBell = true;
}

void TerminalDisplay::bell(const QString& message)
{
  if (_bellMode==NoBell) return;

  //limit the rate at which bells can occur
  //...mainly for sound effects where rapid bells in sequence
  //produce a horrible noise
  if ( _allowBell )
  {
    _allowBell = false;
    QTimer::singleShot(500,this,SLOT(enableBell()));

    if (_bellMode==SystemBeepBell)
    {
        QApplication::beep();
    }
    else if (_bellMode==NotifyBell)
    {
        emit notifyBell(message);
    }
    else if (_bellMode==VisualBell)
    {
        swapColorTable();
        QTimer::singleShot(200,this,SLOT(swapColorTable()));
    }
  }
}

void TerminalDisplay::selectionChanged()
{
    emit copyAvailable(_screenWindow->selectedText(false).isEmpty() == false);
}

void TerminalDisplay::swapColorTable()
{
  ColorEntry color = _colorTable[1];
  _colorTable[1]=_colorTable[0];
  _colorTable[0]= color;
  _colorsInverted = !_colorsInverted;
  update();
}

void TerminalDisplay::clearImage()
{
  // We initialize _image[_imageSize] too. See makeImage()
  for (int i = 0; i <= _imageSize; i++)
  {
    _image[i].character = ' ';
    _image[i].foregroundColor = CharacterColor(COLOR_SPACE_DEFAULT,
                                               DEFAULT_FORE_COLOR);
    _image[i].backgroundColor = CharacterColor(COLOR_SPACE_DEFAULT,
                                               DEFAULT_BACK_COLOR);
    _image[i].rendition = DEFAULT_RENDITION;
  }
}

void TerminalDisplay::calcGeometry()
{
  _scrollBar->resize(_scrollBar->sizeHint().width(), contentsRect().height());
  int scrollBarWidth = _scrollBar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, _scrollBar)
                       ? 0 : _scrollBar->width();
  switch(_scrollbarLocation)
  {
    case QTermWidget::NoScrollBar :
     _leftMargin = _leftBaseMargin;
     _contentWidth = contentsRect().width() - 2 * _leftBaseMargin;
     break;
    case QTermWidget::ScrollBarLeft :
     _leftMargin = _leftBaseMargin + scrollBarWidth;
     _contentWidth = contentsRect().width() - 2 * _leftBaseMargin - scrollBarWidth;
     _scrollBar->move(contentsRect().topLeft());
     break;
    case QTermWidget::ScrollBarRight:
     _leftMargin = _leftBaseMargin;
     _contentWidth = contentsRect().width()  - 2 * _leftBaseMargin - scrollBarWidth;
     _scrollBar->move(contentsRect().topRight() - QPoint(_scrollBar->width()-1, 0));
     break;
  }

  _topMargin = _topBaseMargin;
  _contentHeight = contentsRect().height() - 2 * _topBaseMargin + /* mysterious */ 1;

  if (!_isFixedSize)
  {
     // ensure that display is always at least one column wide
     _columns = qMax(1,_contentWidth / _fontWidth);
     _usedColumns = qMin(_usedColumns,_columns);

     // ensure that display is always at least one line high
     _lines = qMax(1,_contentHeight / _fontHeight);
     _usedLines = qMin(_usedLines,_lines);
  }
}

void TerminalDisplay::makeImage()
{
  calcGeometry();

  // confirm that array will be of non-zero size, since the painting code
  // assumes a non-zero array length
  Q_ASSERT( _lines > 0 && _columns > 0 );
  Q_ASSERT( _usedLines <= _lines && _usedColumns <= _columns );

  _imageSize=_lines*_columns;

  // We over-commit one character so that we can be more relaxed in dealing with
  // certain boundary conditions: _image[_imageSize] is a valid but unused position
  _image = new Character[_imageSize+1];

  clearImage();
}

// calculate the needed size, this must be synced with calcGeometry()
void TerminalDisplay::setSize(int columns, int lines)
{
  int scrollBarWidth = (_scrollBar->isHidden()
                        || _scrollBar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, _scrollBar))
                       ? 0 : _scrollBar->sizeHint().width();
  int horizontalMargin = 2 * _leftBaseMargin;
  int verticalMargin = 2 * _topBaseMargin;

  QSize newSize = QSize( horizontalMargin + scrollBarWidth + (columns * _fontWidth)  ,
                 verticalMargin + (lines * _fontHeight)   );

  if ( newSize != size() )
  {
    _size = newSize;
    updateGeometry();
  }
}

void TerminalDisplay::setFixedSize(int cols, int lins)
{
  _isFixedSize = true;

  //ensure that display is at least one line by one column in size
  _columns = qMax(1,cols);
  _lines = qMax(1,lins);
  _usedColumns = qMin(_usedColumns,_columns);
  _usedLines = qMin(_usedLines,_lines);

  if (_image)
  {
     delete[] _image;
     makeImage();
  }
  setSize(cols, lins);
  QWidget::setFixedSize(_size);
}

QSize TerminalDisplay::sizeHint() const
{
  return _size;
}


/* --------------------------------------------------------------------- */
/*                                                                       */
/* Drag & Drop                                                           */
/*                                                                       */
/* --------------------------------------------------------------------- */

void TerminalDisplay::dragEnterEvent(QDragEnterEvent* event)
{
  if (event->mimeData()->hasFormat(QLatin1String("text/plain")))
      event->acceptProposedAction();
  if (event->mimeData()->urls().count())
      event->acceptProposedAction();
}

void TerminalDisplay::dropEvent(QDropEvent* event)
{
  //KUrl::List urls = KUrl::List::fromMimeData(event->mimeData());
  QList<QUrl> urls = event->mimeData()->urls();

  QString dropText;
  if (!urls.isEmpty())
  {
    // TODO/FIXME: escape or quote pasted things if necessary...
    for ( int i = 0 ; i < urls.count() ; i++ )
    {
        //KUrl url = KIO::NetAccess::mostLocalUrl( urls[i] , 0 );
        QUrl url = urls[i];

        QString urlText;

        if (url.isLocalFile())
            urlText = url.path();
        else
            urlText = url.toString();

        // in future it may be useful to be able to insert file names with drag-and-drop
        // without quoting them (this only affects paths with spaces in)
        //urlText = KShell::quoteArg(urlText);

        QChar q(QLatin1Char('\''));
        dropText += q + QString(urlText).replace(q, QLatin1String("'\\''")) + q;
        dropText += QLatin1Char(' ');
    }
  }
  else
  {
    dropText = event->mimeData()->text();

    dropText.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    dropText.replace(QLatin1Char('\n'), QLatin1Char('\r'));
    if (_trimPastedTrailingNewlines)
    {
      static const QRegularExpression regexp{u"\\r+$"_s};
      dropText.replace(regexp, QString());
    }
    if (_confirmMultilinePaste && dropText.contains(QLatin1Char('\r')))
    {
      if (!multilineConfirmation(dropText))
      {
        return;
      }
    }
  }

  emit sendStringToEmu(dropText.toLocal8Bit().constData());
}

void TerminalDisplay::doDrag()
{
  dragInfo.state = diDragging;
  dragInfo.dragObject = new QDrag(this);
  QMimeData *mimeData = new QMimeData;
  mimeData->setText(QApplication::clipboard()->text(QClipboard::Selection));
  dragInfo.dragObject->setMimeData(mimeData);
  dragInfo.dragObject->exec(Qt::CopyAction);
  // Don't delete the QTextDrag object.  Qt will delete it when it's done with it.
}

void TerminalDisplay::outputSuspended(bool suspended)
{
    //create the label when this function is first called
    if (!_outputSuspendedLabel)
    {
            //This label includes a link to an English language website
            //describing the 'flow control' (Xon/Xoff) feature found in almost
            //all terminal emulators.
            //If there isn't a suitable article available in the target language the link
            //can simply be removed.
            _outputSuspendedLabel = new QLabel( tr("<qt>Output has been "
                                                "<a href=\"http://en.wikipedia.org/wiki/Flow_control\">suspended</a>"
                                                " by pressing Ctrl+S."
                                               "  Press <b>Ctrl+Q</b> to resume.</qt>"),
                                               this );

            QPalette palette(_outputSuspendedLabel->palette());
            //KColorScheme::adjustBackground(palette,KColorScheme::NeutralBackground);
            _outputSuspendedLabel->setPalette(palette);
            _outputSuspendedLabel->setAutoFillBackground(true);
            _outputSuspendedLabel->setBackgroundRole(QPalette::Base);
            _outputSuspendedLabel->setFont(QApplication::font());
            _outputSuspendedLabel->setContentsMargins(5, 5, 5, 5);

            //enable activation of "Xon/Xoff" link in label
            _outputSuspendedLabel->setTextInteractionFlags(Qt::LinksAccessibleByMouse |
                                                          Qt::LinksAccessibleByKeyboard);
            _outputSuspendedLabel->setOpenExternalLinks(true);
            _outputSuspendedLabel->setVisible(false);

            _gridLayout->addWidget(_outputSuspendedLabel);
            _gridLayout->addItem( new QSpacerItem(0,0,QSizePolicy::Expanding,
                                                      QSizePolicy::Expanding),
                                 1,0);

    }

    _outputSuspendedLabel->setVisible(suspended);
}

uint TerminalDisplay::lineSpacing() const
{
  return _lineSpacing;
}

void TerminalDisplay::setLineSpacing(uint i)
{
  _lineSpacing = i;
  setVTFont(font()); // Trigger an update.
}

int TerminalDisplay::margin() const
{
    return _topBaseMargin;
}

void TerminalDisplay::setMargin(int i)
{
    _topBaseMargin = i;
    _leftBaseMargin = i;
}

AutoScrollHandler::AutoScrollHandler(QWidget* parent)
: QObject(parent)
, _timerId(0)
{
    parent->installEventFilter(this);
}
void AutoScrollHandler::timerEvent(QTimerEvent* event)
{
    if (event->timerId() != _timerId)
        return;

    QMouseEvent mouseEvent(QEvent::MouseMove,
                           widget()->mapFromGlobal(QCursor::pos()),
                           QCursor::pos(),
                           Qt::NoButton,
                           Qt::LeftButton,
                           Qt::NoModifier);

    QApplication::sendEvent(widget(),&mouseEvent);
}
bool AutoScrollHandler::eventFilter(QObject* watched,QEvent* event)
{
    Q_ASSERT( watched == parent() );
    Q_UNUSED( watched )

    QMouseEvent* mouseEvent = (QMouseEvent*)event;
    switch (event->type())
    {
        case QEvent::MouseMove:
        {
            bool mouseInWidget = widget()->rect().contains(mouseEvent->pos());

            if (mouseInWidget)
            {
                if (_timerId)
                    killTimer(_timerId);
                _timerId = 0;
            }
            else
            {
                if (!_timerId && (mouseEvent->buttons() & Qt::LeftButton))
                    _timerId = startTimer(100);
            }
                break;
        }
        case QEvent::MouseButtonRelease:
            if (_timerId && (mouseEvent->buttons() & ~Qt::LeftButton))
            {
                killTimer(_timerId);
                _timerId = 0;
            }
        break;
        default:
        break;
    };

    return false;
}

ScrollBar::ScrollBar(QWidget* parent) : QScrollBar(parent) {}

void ScrollBar::enterEvent(QEnterEvent* event)
{
  // show the mouse cursor that was auto-hidden
  if (gs_deadSpot.x() > -1)
  {
    gs_deadSpot = QPoint(-1,-1);
    QApplication::restoreOverrideCursor();
  }
  QScrollBar::enterEvent(event);
}

//#include "TerminalDisplay.moc"
