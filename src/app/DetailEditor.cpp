//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See DetailEditor.h.
//===========================================================================//
#include "DetailEditor.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMimeData>
#include <QDrag>
#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QStyle>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QScrollArea>
#include <QSettings>
#include <QScrollBar>
#include <QSplitter>
#include <QStandardItemModel>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include "FileDialogs.h"
#include "ImageFiles.h"
#include "InterfaceMode.h"
#include "SpinBoxes.h"
#include "ChoiceBoxes.h"
#include "DetailPreview.h"
#include "KvClipboard.h"
#include "MenuPicker.h"
#include "TextureCanvas.h"
#include "texture/Build.h"
#include "vfs/Vfs.h"

using namespace vt::detail;
using vt::kv1::CNode;

namespace
{
// By detail.vbsp file: the sprite material last used with it.
constexpr auto SPRITE_MATERIALS_KEY = "detailSpriteMaterials";

//-----------------------------------------------------------------------------
// Purpose: Store paths on widgets without exposing node pointers across edits.
//-----------------------------------------------------------------------------
QVariant PathData( const NodePath_t &path )
{
	QVariantList values;
	for ( const auto n : path )
	{
		values << QVariant::fromValue( static_cast<qulonglong>( n ) );
	}
	return values;
}
//-----------------------------------------------------------------------------
// Purpose: Restore a document path from a list item or a card.
//-----------------------------------------------------------------------------
NodePath_t DataPath( const QVariant &data )
{
	NodePath_t path;
	for ( const auto &value : data.toList() )
	{
		path.push_back( static_cast<std::size_t>( value.toULongLong() ) );
	}
	return path;
}
//-----------------------------------------------------------------------------
// Purpose: Give fields stable names so focus can survive rebuilding cards.
//-----------------------------------------------------------------------------
QString FieldName( const NodePath_t &path, const QString &szKey )
{
	QString szName = szKey;
	for ( auto n : path )
	{
		szName += u'/' + QString::number( n );
	}
	return szName;
}
//-----------------------------------------------------------------------------
// Purpose: Pick a name that does not collide with an existing child.
//-----------------------------------------------------------------------------
std::string UniqueName( const CNode &parent, std::string_view szBase )
{
	for ( int n = 1;; ++n )
	{
		std::string szName = std::string( szBase ) + std::to_string( n );
		if ( !parent.Find( szName ) )
		{
			return szName;
		}
	}
}
} // namespace

class CDetailSheet : public CTextureCanvas
{
public:
	struct Rect_t
	{
		NodePath_t m_Path;
		QRectF m_Rect;
	};
	std::vector<Rect_t> m_Rects;
	NodePath_t m_Selected;
	std::function<void( NodePath_t )> m_pfnSelect;
	std::function<void( QRectF )> m_pfnRect;   // the selected entry moved, resized or drawn anew
	std::function<void( QPointF )> m_pfnMove;  // the selected type or group's sprites moved by this much
	std::function<void( QPointF )> m_pfnCopy;  // Ctrl-drag: a copy of the selection, its sprites moved by this much
	//-----------------------------------------------------------------------------
	// Purpose: Draw selectable rectangles over the shared texture canvas. The selected entry has
	//          handles to move and resize it; a selected type or group has all its sprites lit,
	//          to move together.
	//-----------------------------------------------------------------------------
	CDetailSheet()
	{
		setObjectName( QStringLiteral( "detailSheet" ) );
		setMouseTracking( true );
		// Focus for Shift during a resize.
		setFocusPolicy( Qt::ClickFocus );
		setToolTip( tr( "Click a rectangle to select its entry. Drag inside the selected one to move it, or its handles to resize it "
						"(Shift: in proportion; Alt: from its centre); "
						"with a group or type selected, drag any of its sprites to move them all. Ctrl-drag (or Ctrl+D) duplicates "
						"the selection; drag elsewhere to draw the entry's rectangle anew. (Sprites can't be turned: the file has no "
						"angle for them.) Middle-drag pans; the wheel zooms." ) );
		m_pfnOverlay = [ this ]( QPainter &painter ) {
			const bool bMoving = m_nMode == MODE_MOVE || m_nMode == MODE_RESIZE;
			const QPointF delta = bMoving ? m_Live.topLeft() - m_Start.topLeft() : QPointF{};
			const bool bEntry = Selected() != nullptr;
			for ( const auto &entry : m_Rects )
			{
				const bool bLit = IsMember( entry.m_Path );
				QPen pen( bLit ? QColor( 255, 180, 40 ) : QColor( 60, 190, 240 ) );
				pen.setCosmetic( true );
				pen.setWidth( bLit ? 2 : 1 );
				painter.setPen( pen );
				painter.drawRect( !bLit || !bMoving ? entry.m_Rect : bEntry ? m_Live
																			: entry.m_Rect.translated( delta ) );
				if ( bLit && m_bCopying )
				{
					painter.drawRect( entry.m_Rect );
				}
			}
			if ( const QRectF *pSelected = Selected() )
			{
				// The handles, a fixed size on screen.
				const QRectF shown = bMoving ? m_Live : *pSelected;
				const double flHalf = 4.0 / GetScale();
				QPen pen( QColor( 40, 30, 10 ) );
				pen.setCosmetic( true );
				painter.setPen( pen );
				painter.setBrush( QColor( 255, 200, 70 ) );
				for ( const QPointF &at : Handles( shown ) )
				{
					painter.drawRect( QRectF( at.x() - flHalf, at.y() - flHalf, flHalf * 2, flHalf * 2 ) );
				}
				painter.setBrush( Qt::NoBrush );
			}
			else if ( const auto bounds = Bounds() )
			{
				// A type or group: a dashed box round all of its sprites.
				QPen pen( QColor( 255, 180, 40 ) );
				pen.setCosmetic( true );
				pen.setStyle( Qt::DashLine );
				painter.setPen( pen );
				painter.drawRect( bMoving ? m_Live : *bounds );
			}
			if ( m_nMode == MODE_DRAW )
			{
				QPen pen( Qt::white );
				pen.setCosmetic( true );
				pen.setStyle( Qt::DashLine );
				painter.setPen( pen );
				painter.drawRect( QRectF( m_From, m_To ).normalized() );
			}
		};
	}

	//-----------------------------------------------------------------------------
	// Purpose: Whether an entry is the selection or inside it (a selected type or group).
	//-----------------------------------------------------------------------------
	[[nodiscard]] bool IsMember( const NodePath_t &path ) const
	{
		return m_Selected.size() >= 2 && path.size() >= m_Selected.size() && std::equal( m_Selected.begin(), m_Selected.end(), path.begin() );
	}
	//-----------------------------------------------------------------------------
	// Purpose: The box round every sprite of the selection, if it has any.
	//-----------------------------------------------------------------------------
	[[nodiscard]] std::optional<QRectF> Bounds() const
	{
		std::optional<QRectF> bounds;
		for ( const auto &entry : m_Rects )
		{
			if ( IsMember( entry.m_Path ) )
			{
				bounds = bounds ? bounds->united( entry.m_Rect ) : entry.m_Rect;
			}
		}
		return bounds;
	}

protected:
	//-----------------------------------------------------------------------------
	// Purpose: A handle of the selected rectangle, inside the selection (move), or elsewhere (draw anew).
	//-----------------------------------------------------------------------------
	void mousePressEvent( QMouseEvent *pEvent ) override
	{
		if ( pEvent->button() == Qt::LeftButton && !GetImage().isNull() )
		{
			m_From = ImagePoint( pEvent->position() );
			m_To = m_From;
			m_nMode = MODE_NONE;
			m_bCopying = false;
			if ( const QRectF *pSelected = Selected() )
			{
				m_Start = *pSelected;
				m_nHandle = HandleAt( pEvent->position() );
				m_nMode = m_nHandle >= 0 ? MODE_RESIZE : pSelected->contains( m_From ) ? MODE_MOVE
																					   : MODE_NONE;
			}
			else if ( const auto bounds = Bounds(); bounds && OnMember( m_From ) )
			{
				m_Start = *bounds;
				m_nMode = MODE_MOVE;
			}
			m_Live = m_Start;
			m_bCopying = m_nMode == MODE_MOVE && ( pEvent->modifiers() & Qt::ControlModifier ) && m_pfnCopy;
			if ( m_nMode == MODE_NONE && QRectF( GetImage().rect() ).contains( m_From ) )
			{
				m_nMode = MODE_DRAW;
			}
			return;
		}
		CTextureCanvas::mousePressEvent( pEvent );
	}
	//-----------------------------------------------------------------------------
	// Purpose: Follow the drag; with no button, show what a press there would do.
	//-----------------------------------------------------------------------------
	void mouseMoveEvent( QMouseEvent *pEvent ) override
	{
		if ( pEvent->buttons() & Qt::MiddleButton )
		{
			QMouseEvent moved( pEvent->type(), pEvent->position(), pEvent->globalPosition(), Qt::NoButton, Qt::LeftButton, pEvent->modifiers() );
			CTextureCanvas::mouseMoveEvent( &moved );
			return;
		}
		if ( !( pEvent->buttons() & Qt::LeftButton ) )
		{
			static constexpr Qt::CursorShape CURSORS[] = { Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor, Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor };
			const int nHandle = Selected() ? HandleAt( pEvent->position() ) : -1;
			const bool bInside = OnMember( ImagePoint( pEvent->position() ) );
			setCursor( nHandle >= 0 ? CURSORS[ nHandle ] : bInside && ( pEvent->modifiers() & Qt::ControlModifier ) ? Qt::DragCopyCursor
					: bInside                                                                                       ? Qt::SizeAllCursor
																													: Qt::CrossCursor );
			return;
		}
		m_To = ImagePoint( pEvent->position() );
		const QRectF bounds( GetImage().rect() );
		const QPointF delta = m_To - m_From;
		if ( m_nMode == MODE_MOVE )
		{
			// Kept whole on the sheet.
			QRectF moved = m_Start.translated( std::round( delta.x() ), std::round( delta.y() ) );
			moved.moveLeft( std::clamp( moved.left(), 0.0, std::max( 0.0, bounds.width() - moved.width() ) ) );
			moved.moveTop( std::clamp( moved.top(), 0.0, std::max( 0.0, bounds.height() - moved.height() ) ) );
			m_Live = moved;
		}
		else if ( m_nMode == MODE_RESIZE )
		{
			m_Live = Resized( m_To, pEvent->modifiers() );
		}
		update();
	}
	//-----------------------------------------------------------------------------
	// Purpose: The selected rectangle with the dragged handle at a point, in whole texels and on
	//          the sheet. The modifiers are an image editor's: Shift keeps its proportions, Alt
	//          keeps its centre where it was (the opposite side moves the other way).
	//-----------------------------------------------------------------------------
	[[nodiscard]] QRectF Resized( QPointF to, Qt::KeyboardModifiers nModifiers ) const
	{
		const bool bCentred = nModifiers & Qt::AltModifier;
		const bool bProportional = nModifiers & Qt::ShiftModifier;
		// Handles go round from the top left: 0 1 2 / 7 . 3 / 6 5 4.
		const QRectF bounds( GetImage().rect() );
		const bool bLeft = m_nHandle == 0 || m_nHandle == 6 || m_nHandle == 7;
		const bool bRight = m_nHandle >= 2 && m_nHandle <= 4;
		const bool bTop = m_nHandle <= 2;
		const bool bBottom = m_nHandle >= 4 && m_nHandle <= 6;
		// One side of the rectangle: its low and high edges, the side the handle drags (if any),
		// and the sheet's length that way.
		struct Axis_t
		{
			double m_flLow, m_flHigh;
			bool m_bLow, m_bHigh;
			double m_flPointer, m_flSheet;
			bool m_bCentred; // grows both ways (Alt, or the side a proportional edge handle doesn't drag)
		};
		Axis_t axes[ 2 ] = {
			{ m_Start.left(), m_Start.right(), bLeft, bRight, std::clamp( std::round( to.x() ), 0.0, bounds.width() ), bounds.width(), bCentred },
			{ m_Start.top(), m_Start.bottom(), bTop, bBottom, std::clamp( std::round( to.y() ), 0.0, bounds.height() ), bounds.height(), bCentred },
		};
		const auto dragged = []( const Axis_t &axis ) { return axis.m_bLow || axis.m_bHigh; };
		// The low edge of a span of flSize on an axis, kept where its anchor (or middle) is. Both
		// edges are whole texels: a centred span keeps the original's odd or even length.
		const auto place = []( const Axis_t &axis, double flSize ) {
			return axis.m_bCentred ? ( axis.m_flLow + axis.m_flHigh - flSize ) / 2 : axis.m_bLow ? axis.m_flHigh - flSize
																								 : axis.m_flLow;
		};
		// The longest span the sheet has room for, and the shortest a span may be.
		const auto room = []( const Axis_t &axis ) {
			return axis.m_bCentred ? std::min( axis.m_flLow + axis.m_flHigh, 2 * axis.m_flSheet - axis.m_flLow - axis.m_flHigh ) : axis.m_bLow ? axis.m_flHigh
																																			   : axis.m_flSheet - axis.m_flLow;
		};
		const auto shortest = []( const Axis_t &axis ) { return axis.m_bCentred ? 2.0 - std::fmod( axis.m_flHigh - axis.m_flLow, 2.0 ) : 1.0; };
		// The span the pointer asks for on a dragged axis.
		const auto wanted = []( const Axis_t &axis ) {
			// Centred, past the middle asks for less than nothing, as past the anchor does.
			const double flMiddle = ( axis.m_flLow + axis.m_flHigh ) / 2;
			return axis.m_bCentred ? 2 * ( axis.m_bLow ? flMiddle - axis.m_flPointer : axis.m_flPointer - flMiddle ) : axis.m_bLow ? axis.m_flHigh - axis.m_flPointer
																																   : axis.m_flPointer - axis.m_flLow;
		};
		// A length on an axis, whole (and of the right parity when centred), within its limits.
		const auto fit = [ & ]( const Axis_t &axis, double flSize ) {
			const double flStart = axis.m_flHigh - axis.m_flLow;
			flSize = axis.m_bCentred ? flStart + 2 * std::round( ( flSize - flStart ) / 2 ) : std::round( flSize );
			return std::clamp( flSize, shortest( axis ), std::max( shortest( axis ), room( axis ) ) );
		};
		double flSizes[ 2 ];
		if ( bProportional )
		{
			// An edge handle grows the other side both ways, as image editors do.
			for ( Axis_t &axis : axes )
			{
				axis.m_bCentred |= !dragged( axis );
			}
			// The scale the pointer asks for: on a corner, whichever side asks for more.
			double flScale = 0;
			double flLimit = std::numeric_limits<double>::max();
			for ( const Axis_t &axis : axes )
			{
				const double flStart = axis.m_flHigh - axis.m_flLow;
				if ( dragged( axis ) )
				{
					flScale = std::max( flScale, wanted( axis ) / flStart );
				}
				flLimit = std::min( flLimit, room( axis ) / flStart );
			}
			flScale = std::min( flScale, flLimit );
			for ( int i = 0; i < 2; ++i )
			{
				flSizes[ i ] = fit( axes[ i ], ( axes[ i ].m_flHigh - axes[ i ].m_flLow ) * flScale );
			}
		}
		else
		{
			for ( int i = 0; i < 2; ++i )
			{
				flSizes[ i ] = dragged( axes[ i ] ) ? fit( axes[ i ], wanted( axes[ i ] ) ) : axes[ i ].m_flHigh - axes[ i ].m_flLow;
			}
		}
		return QRectF( place( axes[ 0 ], flSizes[ 0 ] ), place( axes[ 1 ], flSizes[ 1 ] ), flSizes[ 0 ], flSizes[ 1 ] );
	}
	//-----------------------------------------------------------------------------
	// Purpose: Pressing or letting go of Shift or Alt mid-resize changes it at once, without a move.
	//-----------------------------------------------------------------------------
	bool ResizeModifierKey( QKeyEvent *pEvent, bool bDown )
	{
		const Qt::KeyboardModifier nModifier = pEvent->key() == Qt::Key_Shift ? Qt::ShiftModifier : pEvent->key() == Qt::Key_Alt ? Qt::AltModifier
																																 : Qt::NoModifier;
		if ( nModifier == Qt::NoModifier || m_nMode != MODE_RESIZE )
		{
			return false;
		}
		// Whether the key's own modifier is in the event differs between platforms.
		m_Live = Resized( m_To, bDown ? pEvent->modifiers() | nModifier : pEvent->modifiers() & ~nModifier );
		update();
		return true;
	}
	void keyPressEvent( QKeyEvent *pEvent ) override
	{
		if ( !ResizeModifierKey( pEvent, true ) )
		{
			CTextureCanvas::keyPressEvent( pEvent );
		}
	}
	void keyReleaseEvent( QKeyEvent *pEvent ) override
	{
		if ( !ResizeModifierKey( pEvent, false ) )
		{
			CTextureCanvas::keyReleaseEvent( pEvent );
		}
	}
	//-----------------------------------------------------------------------------
	// Purpose: Commit a move, resize or copy, select a hit rectangle, or commit a drawn one.
	//-----------------------------------------------------------------------------
	void mouseReleaseEvent( QMouseEvent *pEvent ) override
	{
		if ( pEvent->button() != Qt::LeftButton || m_nMode == MODE_NONE )
		{
			return;
		}
		const Mode_t nMode = m_nMode;
		const bool bCopying = m_bCopying;
		m_nMode = MODE_NONE;
		m_bCopying = false;
		m_To = ImagePoint( pEvent->position() );
		if ( nMode == MODE_RESIZE )
		{
			m_Live = Resized( m_To, pEvent->modifiers() );
		}
		const bool bClick = QLineF( m_From, m_To ).length() * GetScale() < 4;
		const QPointF delta = m_Live.topLeft() - m_Start.topLeft();
		if ( ( nMode == MODE_MOVE || nMode == MODE_RESIZE ) && !bClick )
		{
			if ( bCopying )
			{
				m_pfnCopy( delta );
			}
			else if ( Selected() )
			{
				if ( m_pfnRect && m_Live != m_Start )
				{
					m_pfnRect( m_Live );
				}
			}
			else if ( m_pfnMove && !delta.isNull() )
			{
				m_pfnMove( delta );
			}
		}
		else if ( bClick )
		{
			// Cycle overlapping rectangles so entries sharing a sprite remain reachable.
			std::vector<NodePath_t> hits;
			for ( const auto &entry : m_Rects )
			{
				if ( entry.m_Rect.contains( m_To ) )
				{
					hits.push_back( entry.m_Path );
				}
			}
			if ( !hits.empty() && m_pfnSelect )
			{
				auto it = std::ranges::find( hits, m_Selected );
				m_pfnSelect( it != hits.end() && ++it != hits.end() ? *it : hits.front() );
			}
		}
		else if ( m_pfnRect )
		{
			// Whole texels, as moving and resizing keep them.
			const auto texel = []( QPointF point ) { return QPointF( std::round( point.x() ), std::round( point.y() ) ); };
			const QRectF area = QRectF( texel( m_From ), texel( m_To ) ).normalized().intersected( QRectF( GetImage().rect() ) );
			if ( area.width() >= 1 && area.height() >= 1 )
			{
				m_pfnRect( area );
			}
		}
		update();
	}

private:
	enum Mode_t
	{
		MODE_NONE,
		MODE_DRAW,
		MODE_MOVE,
		MODE_RESIZE,
	};
	//-----------------------------------------------------------------------------
	// Purpose: The selected entry's rectangle on the sheet, if it has one.
	//-----------------------------------------------------------------------------
	[[nodiscard]] const QRectF *Selected() const
	{
		const auto it = std::ranges::find( m_Rects, m_Selected, &Rect_t::m_Path );
		return it == m_Rects.end() ? nullptr : &it->m_Rect;
	}
	//-----------------------------------------------------------------------------
	// Purpose: Whether a point of the sheet is on one of the selection's sprites.
	//-----------------------------------------------------------------------------
	[[nodiscard]] bool OnMember( QPointF at ) const
	{
		return std::ranges::any_of( m_Rects, [ & ]( const Rect_t &entry ) { return IsMember( entry.m_Path ) && entry.m_Rect.contains( at ); } );
	}
	//-----------------------------------------------------------------------------
	// Purpose: The eight handles, from the top left round.
	//-----------------------------------------------------------------------------
	[[nodiscard]] static std::array<QPointF, 8> Handles( const QRectF &r )
	{
		const QPointF c = r.center();
		return { r.topLeft(), QPointF( c.x(), r.top() ), r.topRight(), QPointF( r.right(), c.y() ), r.bottomRight(), QPointF( c.x(), r.bottom() ), r.bottomLeft(), QPointF( r.left(), c.y() ) };
	}
	//-----------------------------------------------------------------------------
	// Purpose: The handle of the selected rectangle under a point of the widget, or -1.
	//-----------------------------------------------------------------------------
	[[nodiscard]] int HandleAt( QPointF at ) const
	{
		const QRectF *pSelected = Selected();
		if ( !pSelected )
		{
			return -1;
		}
		const auto handles = Handles( *pSelected );
		for ( std::size_t i = 0; i < handles.size(); i++ )
		{
			const QPointF onScreen = ImageOrigin() + handles[ i ] * GetScale();
			if ( std::abs( onScreen.x() - at.x() ) <= 6 && std::abs( onScreen.y() - at.y() ) <= 6 )
			{
				return static_cast<int>( i );
			}
		}
		return -1;
	}

	QPointF m_From;
	QPointF m_To;
	QRectF m_Start; // the selected rectangle (or the selection's box) when the drag began
	QRectF m_Live;  // it as the drag has it now
	Mode_t m_nMode = MODE_NONE;
	bool m_bCopying = false;
	int m_nHandle = -1;
};

namespace
{
constexpr auto DRAG_SOURCE_FORMAT = "application/x-vomit-tools-detail-path";
// The cards look as the sound editor's do: a tab with the name over a body of rows, the selected
// one outlined in the highlight colour. The group box underneath draws nothing of its own.
const QString CARD_STYLE = QStringLiteral( R"(
QGroupBox#detailCard { border: none; margin: 0px; padding: 0px; }
QGroupBox#detailCard::title { color: transparent; height: 0px; padding: 0px; margin: 0px; }
QLabel#cardTab {
	border: 1px solid palette(mid);
	border-bottom: none;
	border-top-left-radius: 7px;
	border-top-right-radius: 7px;
	padding: 4px 12px;
	background: palette(button);
	font-weight: 600;
}
QLabel#cardTab[selected="true"] { border-color: palette(highlight); background: palette(highlight); color: palette(highlighted-text); }
QFrame#cardBody {
	border: 1px solid palette(mid);
	border-radius: 7px;
	border-top-left-radius: 0px;
	background: palette(base);
}
QFrame#cardBody[selected="true"] { border-color: palette(highlight); }
)" );

//-----------------------------------------------------------------------------
// Purpose: Which editor a drag came from and the path it took, so a drop in the same file moves.
//-----------------------------------------------------------------------------
QByteArray DragSourceData( const void *pEditor, const NodePath_t &path )
{
	QStringList parts{ QString::number( reinterpret_cast<quintptr>( pEditor ) ) };
	for ( std::size_t n : path )
	{
		parts << QString::number( n );
	}
	return parts.join( u',' ).toLatin1();
}
std::optional<NodePath_t> DragSourceFrom( const QMimeData *pData, const void *pEditor )
{
	const QList<QByteArray> parts = pData ? pData->data( QString::fromLatin1( DRAG_SOURCE_FORMAT ) ).split( ',' ) : QList<QByteArray>{};
	if ( parts.size() < 3 || parts.front().toULongLong() != reinterpret_cast<quintptr>( pEditor ) )
	{
		return std::nullopt;
	}
	NodePath_t path;
	for ( qsizetype i = 1; i < parts.size(); ++i )
	{
		path.push_back( parts[ i ].toULongLong() );
	}
	return path;
}
//-----------------------------------------------------------------------------
// Purpose: The level a block from elsewhere belongs at, from what it holds: 2 a type, 3 a group,
//          4 an entry; 0 a field.
//-----------------------------------------------------------------------------
std::size_t DepthOf( const CNode &node )
{
	if ( !node.IsBlock() )
	{
		return 0;
	}
	const auto holdsEntryKeys = []( const CNode &block ) {
		return block.Find( "sprite" ) || block.Find( "model" ) || block.Find( "amount" ) || block.Find( "spritesize" ) || block.Find( "detailOrientation" );
	};
	if ( node.Find( "density" ) )
	{
		return 2;
	}
	if ( node.Find( "alpha" ) )
	{
		return 3;
	}
	if ( holdsEntryKeys( node ) )
	{
		return 4;
	}
	const auto &children = node.GetChildren();
	if ( std::ranges::any_of( children, []( const CNode &child ) { return child.IsBlock() && child.Find( "alpha" ); } ) )
	{
		return 2;
	}
	return std::ranges::any_of( children, [ & ]( const CNode &child ) { return child.IsBlock() && holdsEntryKeys( child ); } ) ? 3 : 4;
}
} // namespace

//-----------------------------------------------------------------------------
// Purpose: A type, group or entry as a panel: clicking its title (or anywhere not a field) selects
//          it, dragging it moves it (Ctrl: copies it), and blocks dropped on it land inside it or
//          beside it, from this file or another.
//-----------------------------------------------------------------------------
class CDetailCard : public QGroupBox
{
public:
	enum Hint_t
	{
		HINT_NONE,
		HINT_INTO,
		HINT_BEFORE,
		HINT_AFTER,
	};
	NodePath_t m_Path;
	std::function<void( const NodePath_t & )> m_pfnSelect;
	std::function<QMimeData *( const NodePath_t & )> m_pfnDragData;
	// Whether data dropped here (bAfter: in the lower half) has somewhere to go, marking where; with
	// bDrop, puts it there. Null data: the drag left, take the mark away.
	std::function<bool( const QMimeData *, const NodePath_t &, bool bAfter, Qt::DropAction, bool bDrop )> m_pfnDrop;

	CDetailCard( const QString &szTitle, NodePath_t path )
		: QGroupBox( szTitle ),
		  m_Path( std::move( path ) )
	{
		setObjectName( QStringLiteral( "detailCard" ) );
		setAcceptDrops( true );
		setFocusPolicy( Qt::ClickFocus );
		setToolTip( tr( "Click the title to select; drag it to move it, Ctrl-drag to copy it. Ctrl+C, Ctrl+V and Ctrl+D copy, paste and duplicate." ) );
		m_pTab = new QLabel( szTitle );
		m_pTab->setObjectName( QStringLiteral( "cardTab" ) );
		m_pTab->setToolTip( toolTip() + u'\n' + tr( "Double-click to rename" ) );
		m_pTab->installEventFilter( this );
		m_pHeader = new QHBoxLayout;
		m_pHeader->setContentsMargins( 0, 0, 0, 0 );
		m_pHeader->setSpacing( 2 );
		m_pHeader->addWidget( m_pTab, 0, Qt::AlignBottom );
		m_pBody = new QFrame;
		m_pBody->setObjectName( QStringLiteral( "cardBody" ) );
		m_pBodyLayout = new QVBoxLayout( m_pBody );
		m_pBodyLayout->setContentsMargins( 8, 6, 6, 6 );
		m_pBodyLayout->setSpacing( 8 );
		auto *pLayout = new QVBoxLayout( this );
		pLayout->setContentsMargins( 0, 0, 0, 0 );
		pLayout->setSpacing( 0 );
		pLayout->addLayout( m_pHeader );
		pLayout->addWidget( m_pBody );
	}

	// The tab's row (buttons go after the tab) and the body's column.
	[[nodiscard]] QHBoxLayout *GetHeader() const { return m_pHeader; }
	[[nodiscard]] QVBoxLayout *GetBody() const { return m_pBodyLayout; }

	// Outlines the tab and body; the style sheet reads the property, so they are polished again.
	void SetSelected( bool bSelected )
	{
		setProperty( "selected", bSelected );
		for ( QWidget *pPart : { static_cast<QWidget *>( m_pTab ), static_cast<QWidget *>( m_pBody ) } )
		{
			pPart->setProperty( "selected", bSelected );
			pPart->style()->unpolish( pPart );
			pPart->style()->polish( pPart );
		}
	}

protected:
	void mousePressEvent( QMouseEvent *pEvent ) override
	{
		if ( pEvent->button() == Qt::LeftButton )
		{
			m_DragFrom = pEvent->position().toPoint();
			setFocus( Qt::MouseFocusReason );
			if ( m_pfnSelect )
			{
				m_pfnSelect( m_Path );
			}
			pEvent->accept();
			return;
		}
		QGroupBox::mousePressEvent( pEvent );
	}
	void mouseMoveEvent( QMouseEvent *pEvent ) override
	{
		if ( !( pEvent->buttons() & Qt::LeftButton ) || !m_pfnDragData || ( pEvent->position().toPoint() - m_DragFrom ).manhattanLength() < QApplication::startDragDistance() )
		{
			return;
		}
		auto *pDrag = new QDrag( this );
		pDrag->setMimeData( m_pfnDragData( m_Path ) );
		pDrag->setPixmap( grab().scaledToWidth( std::min( width(), 260 ), Qt::SmoothTransformation ) );
		pDrag->exec( Qt::MoveAction | Qt::CopyAction, Qt::MoveAction );
	}
	void dragEnterEvent( QDragEnterEvent *pEvent ) override { dragMoveEvent( pEvent ); }
	void dragMoveEvent( QDragMoveEvent *pEvent ) override
	{
		const Qt::DropAction nAction = ( pEvent->modifiers() & Qt::ControlModifier ) ? Qt::CopyAction : Qt::MoveAction;
		if ( !m_pfnDrop || !m_pfnDrop( pEvent->mimeData(), m_Path, pEvent->position().y() > height() / 2.0, nAction, false ) )
		{
			pEvent->ignore();
			return;
		}
		pEvent->setDropAction( nAction );
		pEvent->accept();
	}
	void dragLeaveEvent( QDragLeaveEvent * ) override
	{
		if ( m_pfnDrop )
		{
			m_pfnDrop( nullptr, m_Path, false, Qt::IgnoreAction, false );
		}
	}
	void dropEvent( QDropEvent *pEvent ) override
	{
		const Qt::DropAction nAction = ( pEvent->modifiers() & Qt::ControlModifier ) ? Qt::CopyAction : Qt::MoveAction;
		pEvent->setDropAction( nAction );
		pEvent->accept();
		if ( m_pfnDrop )
		{
			m_pfnDrop( pEvent->mimeData(), m_Path, pEvent->position().y() > height() / 2.0, nAction, true );
		}
	}
	bool eventFilter( QObject *pWatched, QEvent *pEvent ) override
	{
		if ( pWatched == m_pTab && pEvent->type() == QEvent::MouseButtonDblClick && m_pfnRename )
		{
			m_pfnRename( m_Path );
			return true;
		}
		return QGroupBox::eventFilter( pWatched, pEvent );
	}
	void paintEvent( QPaintEvent * ) override
	{
		// The tab and body draw the card; only a drop's mark is drawn here.
		if ( m_nHint == HINT_NONE )
		{
			return;
		}
		QPainter painter( this );
		QPen pen( palette().color( QPalette::Highlight ) );
		pen.setWidth( 3 );
		painter.setPen( pen );
		if ( m_nHint == HINT_INTO )
		{
			painter.drawRect( rect().adjusted( 1, 1, -2, -2 ) );
		}
		else
		{
			const int y = m_nHint == HINT_BEFORE ? 1 : height() - 2;
			painter.drawLine( 0, y, width(), y );
		}
	}

public:
	void SetHint( Hint_t nHint )
	{
		if ( m_nHint != nHint )
		{
			m_nHint = nHint;
			update();
		}
	}

	std::function<void( const NodePath_t & )> m_pfnRename;

private:
	QPoint m_DragFrom;
	Hint_t m_nHint = HINT_NONE;
	QLabel *m_pTab = nullptr;
	QFrame *m_pBody = nullptr;
	QHBoxLayout *m_pHeader = nullptr;
	QVBoxLayout *m_pBodyLayout = nullptr;
};

//-----------------------------------------------------------------------------
// Purpose: Lay out type selection, editable cards, a sprite sheet and navigable messages.
//-----------------------------------------------------------------------------
CDetailEditor::CDetailEditor( CDetailDocument *pDocument, QWidget *pParent )
	: QWidget( pParent ),
	  m_pDocument( pDocument )
{
	pDocument->setParent( this );
	QFile schema( QStringLiteral( ":/data/detail_parameters.txt" ) );
	if ( schema.open( QIODevice::ReadOnly ) )
	{
		m_Schema = CSchema::Parse( schema.readAll().toStdString() );
	}
	auto *pLayout = new QVBoxLayout( this );
	// Flat buttons in a row, as the sound editor's.
	auto *pTools = new QHBoxLayout;
	pTools->setSpacing( 2 );
	const auto toolButton = [ & ]( const QString &szText ) {
		auto *pButton = new QToolButton;
		pButton->setText( szText );
		pButton->setAutoRaise( true );
		pTools->addWidget( pButton );
		return pButton;
	};
	connect( toolButton( tr( "Add detail type" ) ), &QToolButton::clicked, this, &CDetailEditor::AddType );
	pTools->addSpacing( 8 );
	pTools->addWidget( new QLabel( tr( "Sprite material:" ) ) );
	m_pMaterial = new QLineEdit( QStringLiteral( "detail/detailsprites" ) );
	m_pMaterial->setToolTip( tr( "The map's detailmaterial value. This is a preview setting; it is not stored in detail.vbsp." ) );
	pTools->addWidget( m_pMaterial, 1 );
	connect( m_pMaterial, &QLineEdit::editingFinished, this, [ this ] {
		LoadSheet();
		RememberSpriteMaterial();
	} );
	connect( toolButton( tr( "Open texture" ) ), &QToolButton::clicked, this, [ this ] {
		// A missing material has no texture path to open.
		if ( !m_szTexturePath.isEmpty() )
		{
			emit OpenTextureRequested( m_szTexturePath );
		}
	} );
	auto *pRefresh = toolButton( tr( "Refresh" ) );
	pRefresh->setToolTip( tr( "Reload the sprite sheet and scan material references." ) );
	connect( pRefresh, &QToolButton::clicked, this, &CDetailEditor::RefreshRequested );
	connect( toolButton( tr( "Pack pictures…" ) ), &QToolButton::clicked, this, &CDetailEditor::ChoosePictures );
	pTools->addSpacing( 12 );
	m_pIssueCount = new QLabel;
	m_pIssueCount->setObjectName( QStringLiteral( "detailIssueCount" ) );
	pTools->addWidget( m_pIssueCount );
	pLayout->addLayout( pTools );
	auto *pColumns = new QSplitter;
	auto *pTypesHost = new QWidget;
	auto *pTypesLayout = new QVBoxLayout( pTypesHost );
	pTypesLayout->setContentsMargins( 0, 0, 0, 0 );
	auto *pFilter = new QLineEdit;
	pFilter->setObjectName( QStringLiteral( "detailFilter" ) );
	pFilter->setPlaceholderText( tr( "Filter detail types…" ) );
	pTypesLayout->addWidget( pFilter );
	m_pTypes = new QListWidget;
	m_pTypes->setObjectName( QStringLiteral( "detailTypes" ) );
	pTypesLayout->addWidget( m_pTypes, 1 );
	// Below the types: the ground the 3D preview stands them on.
	auto *pGroundLabel = new QLabel( tr( "Ground (for the 3D preview)" ) );
	m_pGround = MakeSearchBox( {} );
	m_pGround->setObjectName( QStringLiteral( "detailGround" ) );
	m_pGround->lineEdit()->setPlaceholderText( tr( "a material, e.g. nature/blendgrassdirt01" ) );
	m_pGround->setToolTip( tr( "Materials whose %detailtype is this type are listed; any other can be typed" ) );
	m_pGroundPicture = new QLabel;
	m_pGroundPicture->setObjectName( QStringLiteral( "detailGroundPicture" ) );
	m_pGroundPicture->setFixedHeight( 96 );
	m_pGroundPicture->setAlignment( Qt::AlignCenter );
	pTypesLayout->addWidget( pGroundLabel );
	pTypesLayout->addWidget( m_pGround );
	pTypesLayout->addWidget( m_pGroundPicture );
	const auto chooseGround = [ this ] {
		m_bGroundChosen = true;
		SetGround( m_pGround->currentText().trimmed() );
	};
	connect( m_pGround->lineEdit(), &QLineEdit::editingFinished, this, chooseGround );
	connect( m_pGround->completer(), qOverload<const QString &>( &QCompleter::activated ), this, [ this, chooseGround ]( const QString &szText ) {
		m_pGround->setEditText( szText );
		chooseGround();
	} );
	connect( pFilter, &QLineEdit::textChanged, this, [ this ]( const QString &szText ) {
		for ( int i = 0; i < m_pTypes->count(); ++i )
		{
			m_pTypes->item( i )->setHidden( !m_pTypes->item( i )->text().contains( szText, Qt::CaseInsensitive ) );
		}
	} );
	m_pTypes->setContextMenuPolicy( Qt::CustomContextMenu );
	connect( m_pTypes, &QWidget::customContextMenuRequested, this, &CDetailEditor::ShowTypesMenu );
	connect( m_pTypes, &QListWidget::currentItemChanged, this, [ this ]( QListWidgetItem *pItem ) {
		if ( pItem && !m_bFilling )
		{
			m_Selected = DataPath( pItem->data( Qt::UserRole ) );
			Rebuild();
		}
	} );
	m_pCards = new QScrollArea;
	m_pCards->setWidgetResizable( true );
	m_pSheet = new CDetailSheet;
	m_pSheet->m_pfnSelect = [ this ]( NodePath_t path ) { SelectNode( std::move( path ) ); };
	m_pSheet->m_pfnRect = [ this ]( QRectF area ) { SetSpriteRect( m_Selected, area ); };
	m_pSheet->m_pfnMove = [ this ]( QPointF delta ) { MoveSprites( m_Selected, delta ); };
	m_pSheet->m_pfnCopy = [ this ]( QPointF delta ) { DuplicateNode( m_Selected, delta ); };
	m_pDuplicate = new QAction( tr( "Duplicate" ), this );
	m_pDuplicate->setObjectName( QStringLiteral( "detailDuplicate" ) );
	m_pDuplicate->setShortcut( QKeySequence( Qt::CTRL | Qt::Key_D ) );
	m_pDuplicate->setShortcutContext( Qt::WidgetWithChildrenShortcut );
	m_pDuplicate->setToolTip( tr( "Copy the selected type, group or entry, its sprites beside the original's (Ctrl+D; or Ctrl-drag them on the sheet)" ) );
	m_pDuplicate->setEnabled( false );
	connect( m_pDuplicate, &QAction::triggered, this, [ this ] { DuplicateNode( m_Selected ); } );
	addAction( m_pDuplicate );
	// Copy and paste the selection; in a field, they are the field's own.
	auto *pCopy = new QAction( tr( "Copy" ), this );
	pCopy->setObjectName( QStringLiteral( "detailCopy" ) );
	pCopy->setShortcut( QKeySequence::Copy );
	pCopy->setShortcutContext( Qt::WidgetWithChildrenShortcut );
	connect( pCopy, &QAction::triggered, this, &CDetailEditor::CopySelection );
	addAction( pCopy );
	auto *pPaste = new QAction( tr( "Paste" ), this );
	pPaste->setObjectName( QStringLiteral( "detailPaste" ) );
	pPaste->setShortcut( QKeySequence::Paste );
	pPaste->setShortcutContext( Qt::WidgetWithChildrenShortcut );
	connect( pPaste, &QAction::triggered, this, &CDetailEditor::PasteAtSelection );
	addAction( pPaste );
	// Clicking into a field selects its card.
	connect( qApp, &QApplication::focusChanged, this, [ this ]( QWidget *, QWidget *pNow ) {
		if ( m_bFilling || !pNow || !m_pCards->isAncestorOf( pNow ) )
		{
			return;
		}
		for ( QWidget *pWidget = pNow; pWidget && pWidget != m_pCards; pWidget = pWidget->parentWidget() )
		{
			if ( auto *pCard = dynamic_cast<CDetailCard *>( pWidget ) )
			{
				if ( pCard->m_Path != m_Selected )
				{
					SelectNode( pCard->m_Path );
				}
				break;
			}
		}
	} );
	// The right: the sheet or the 3D preview.
	m_pPreview = new CDetailPreview;
	m_pSheetButton = new QToolButton;
	m_pSheetButton->setText( tr( "Sprite Sheet" ) );
	m_p3dButton = new QToolButton;
	m_p3dButton->setObjectName( QStringLiteral( "detail3dButton" ) );
	m_p3dButton->setText( tr( "3D Preview" ) );
	auto *pViews = new QButtonGroup( this );
	auto *pSwitch = new QHBoxLayout;
	pSwitch->addStretch();
	for ( QToolButton *pButton : { m_pSheetButton, m_p3dButton } )
	{
		pButton->setCheckable( true );
		pButton->setAutoRaise( true );
		pViews->addButton( pButton );
		pSwitch->addWidget( pButton );
	}
	pSwitch->addStretch();
	// Duplicate sits at the end of the row, for the sheet.
	m_pDuplicateButton = new QToolButton;
	m_pDuplicateButton->setObjectName( QStringLiteral( "detailDuplicateButton" ) );
	m_pDuplicateButton->setDefaultAction( m_pDuplicate );
	m_pDuplicateButton->setIcon( QIcon::fromTheme( QStringLiteral( "edit-copy" ) ) );
	m_pDuplicateButton->setToolButtonStyle( Qt::ToolButtonTextBesideIcon );
	m_pDuplicateButton->setAutoRaise( true );
	pSwitch->addWidget( m_pDuplicateButton );
	m_pSheetButton->setChecked( true );
	m_pRight = new QStackedWidget;
	m_pRight->addWidget( m_pSheet );
	m_pRight->addWidget( m_pPreview );
	auto *pRightHost = new QWidget;
	auto *pRightLayout = new QVBoxLayout( pRightHost );
	pRightLayout->setContentsMargins( 0, 0, 0, 0 );
	pRightLayout->addLayout( pSwitch );
	pRightLayout->addWidget( m_pRight, 1 );
	connect( m_pSheetButton, &QToolButton::clicked, this, [ this ] { ShowPreview( false ); } );
	connect( m_p3dButton, &QToolButton::clicked, this, [ this ] { ShowPreview( true ); } );
	pColumns->addWidget( pTypesHost );
	pColumns->addWidget( m_pCards );
	pColumns->addWidget( pRightHost );
	// The cards have the most room: their rows read across, as the sound editor's do.
	pColumns->setSizes( { 180, 620, 360 } );
	auto *pRows = new QSplitter( Qt::Vertical );
	pRows->addWidget( pColumns );
	m_pMessages = new QTreeWidget;
	m_pMessages->setObjectName( QStringLiteral( "detailMessages" ) );
	m_pMessages->setHeaderLabels( { tr( "Detail type / group / entry" ), tr( "Messages" ) } );
	m_pMessages->setColumnWidth( 0, 270 );
	m_pMessages->header()->setStretchLastSection( true );
	connect( m_pMessages, &QTreeWidget::itemActivated, this, [ this ]( QTreeWidgetItem *pItem ) { SelectNode( DataPath( pItem->data( 0, Qt::UserRole ) ) ); } );
	pRows->addWidget( m_pMessages );
	pRows->setSizes( { 650, 140 } );
	pLayout->addWidget( pRows );
	connect( pDocument, &CDetailDocument::Changed, this, &CDetailEditor::QueueRebuild );
	connect( &CInterfaceMode::Instance(), &CInterfaceMode::Changed, this, &CDetailEditor::QueueRebuild );
	Rebuild();
}

//-----------------------------------------------------------------------------
// Purpose: Defer rebuilding until the value editor has finished emitting its edit signal.
//-----------------------------------------------------------------------------
void CDetailEditor::QueueRebuild()
{
	if ( m_bQueued )
	{
		return;
	}
	m_bQueued = true;
	QTimer::singleShot( 0, this, [ this ] { m_bQueued = false; Rebuild(); } );
}

//-----------------------------------------------------------------------------
// Purpose: Recreate the selected type's cards, retaining scroll and keyboard focus.
//-----------------------------------------------------------------------------
void CDetailEditor::Rebuild()
{
	const int nScroll = m_pCards->verticalScrollBar()->value();
	QString szFocus;
	if ( auto *pFocus = QApplication::focusWidget(); pFocus && m_pCards->isAncestorOf( pFocus ) )
	{
		szFocus = pFocus->objectName();
	}
	m_bFilling = true;
	const auto types = Types( m_pDocument->GetDocument() );
	m_pTypes->clear();
	if ( m_Selected.size() < 2 && !types.empty() )
	{
		m_Selected = types.front().m_Path;
	}
	NodePath_t typePath;
	for ( const auto &type : types )
	{
		auto *pItem = new QListWidgetItem( QString::fromStdString( type.m_szName ), m_pTypes );
		pItem->setData( Qt::UserRole, PathData( type.m_Path ) );
		pItem->setHidden( !pItem->text().contains( findChild<QLineEdit *>( QStringLiteral( "detailFilter" ) )->text(), Qt::CaseInsensitive ) );
		if ( m_Selected.size() >= 2 && type.m_Path[ 0 ] == m_Selected[ 0 ] && type.m_Path[ 1 ] == m_Selected[ 1 ] )
		{
			m_pTypes->setCurrentItem( pItem );
			typePath = type.m_Path;
		}
	}
	if ( typePath.empty() && !types.empty() )
	{
		typePath = types.front().m_Path;
		m_Selected = typePath;
		m_pTypes->setCurrentRow( 0 );
	}
	auto *pHost = new QWidget;
	pHost->setStyleSheet( CARD_STYLE );
	auto *pLayout = new QVBoxLayout( pHost );
	if ( !typePath.empty() )
	{
		pLayout->addWidget( BuildCard( typePath ) );
	}
	else
	{
		pLayout->addWidget( new QLabel( tr( "Add a detail type to begin." ) ) );
	}
	pLayout->addStretch();
	// Cards dropped on a field land on its card, not as text in the field.
	for ( auto *pField : pHost->findChildren<QLineEdit *>() )
	{
		pField->setAcceptDrops( false );
	}
	m_pCards->setWidget( pHost );
	m_pCards->verticalScrollBar()->setValue( nScroll );
	if ( !szFocus.isEmpty() )
	{
		if ( auto *pFocus = pHost->findChild<QWidget *>( szFocus ) )
		{
			pFocus->setFocus();
		}
	}
	m_bFilling = false;
	UpdateSheetRects();
	FillGrounds();
	m_pPreview->SetScene( &m_pDocument->GetDocument(), typePath, m_Selected );
	Check();
}

//-----------------------------------------------------------------------------
// Purpose: Build nested cards using schema-driven names, value boxes and add menus.
//-----------------------------------------------------------------------------
QWidget *CDetailEditor::BuildCard( const NodePath_t &path )
{
	const auto *pNode = Node( m_pDocument->GetDocument(), path );
	auto *pCard = new CDetailCard( QString::fromStdString( pNode->GetKey() ), path );
	pCard->setObjectName( FieldName( path, QStringLiteral( "card" ) ) );
	pCard->SetSelected( path == m_Selected );
	pCard->m_pfnRename = [ this ]( const NodePath_t &renamed ) { RenameNode( renamed ); };
	pCard->m_pfnSelect = [ this ]( const NodePath_t &selected ) { SelectNode( selected ); };
	pCard->m_pfnDragData = [ this ]( const NodePath_t &dragged ) {
		const auto *pDragged = Node( m_pDocument->GetDocument(), dragged );
		QMimeData *pData = NodesMimeData( pDragged ? std::vector<CNode>{ *pDragged } : std::vector<CNode>{} );
		pData->setData( QString::fromLatin1( DRAG_SOURCE_FORMAT ), DragSourceData( this, dragged ) );
		return pData;
	};
	pCard->m_pfnDrop = [ this ]( const QMimeData *pData, NodePath_t target, bool bAfter, Qt::DropAction nAction, bool bDrop ) {
		const auto mark = [ this ]( const NodePath_t &marked, CDetailCard::Hint_t nHint ) {
			for ( auto *pBox : m_pCards->widget()->findChildren<QGroupBox *>() )
			{
				if ( auto *pOther = dynamic_cast<CDetailCard *>( pBox ) )
				{
					pOther->SetHint( pOther->m_Path == marked ? nHint : CDetailCard::HINT_NONE );
				}
			}
		};
		auto nodes = pData ? NodesFromMimeData( pData ) : std::vector<CNode>{};
		if ( nodes.empty() || bDrop )
		{
			mark( {}, CDetailCard::HINT_NONE );
		}
		if ( nodes.empty() )
		{
			return false;
		}
		const auto source = DragSourceFrom( pData, this );
		const auto moveFrom = source && nAction == Qt::MoveAction ? source : std::nullopt;
		const std::size_t nDepth = source ? source->size() : DepthOf( nodes.front() );
		// Over a card inside one of its level, it goes after that one (a group over its entries).
		if ( nDepth >= 2 && target.size() > nDepth )
		{
			target.resize( nDepth );
			bAfter = true;
		}
		const auto place = PlaceAt( nDepth, target, bAfter );
		if ( !place || ( moveFrom && !CanMove( *moveFrom, *place ) ) )
		{
			mark( {}, CDetailCard::HINT_NONE );
			return false;
		}
		if ( bDrop )
		{
			// The cards are made again by the edit, the one dropped on too: after the drop is done.
			QTimer::singleShot( 0, this, [ this, nodes = std::move( nodes ), target, bAfter, moveFrom ] { InsertNodes( nodes, target, bAfter, moveFrom ); } );
			return true;
		}
		mark( target, place->m_bInto ? CDetailCard::HINT_INTO : bAfter ? CDetailCard::HINT_AFTER
																	   : CDetailCard::HINT_BEFORE );
		return true;
	};
	// Right-click, as everywhere: copy and paste, add, rename, delete.
	pCard->setContextMenuPolicy( Qt::CustomContextMenu );
	connect( pCard, &QWidget::customContextMenuRequested, this, [ this, pCard, path ]( const QPoint &at ) { ShowCardMenu( path, pCard->mapToGlobal( at ) ); } );
	// The tab's row: what can be added (blocks one level down, then fields), and delete.
	auto *pAdd = new QToolButton;
	pAdd->setObjectName( FieldName( path, QStringLiteral( "add" ) ) );
	pAdd->setText( QStringLiteral( "+" ) );
	pAdd->setToolTip( path.size() == 2 ? tr( "Add a group or a field" ) : path.size() == 3 ? tr( "Add a sprite, a model or a field" )
																						   : tr( "Add a field" ) );
	pAdd->setAutoRaise( true );
	pAdd->setPopupMode( QToolButton::InstantPopup );
	auto *pMenu = new QMenu( pAdd );
	if ( path.size() == 2 )
	{
		pMenu->addAction( tr( "Group" ), this, [ this, path ] { AddBlock( path, false ); } );
		pMenu->addSeparator();
	}
	if ( path.size() == 3 )
	{
		pMenu->addAction( tr( "Sprite" ), this, [ this, path ] { AddBlock( path, false ); } );
		pMenu->addAction( tr( "Model" ), this, [ this, path ] { AddBlock( path, true ); } );
		pMenu->addSeparator();
	}
	for ( const auto &key : m_Schema.GetKeys() )
	{
		if ( key.m_nDepth != static_cast<int>( path.size() ) || pNode->Find( key.m_szKey ) )
		{
			continue;
		}
		pMenu->addAction( QString::fromStdString( CInterfaceMode::Instance().IsSimple() ? key.m_szLabel : key.m_szKey ), this, [ this, path, key ] { SetField( path, QString::fromStdString( key.m_szKey ), QString::fromStdString( key.m_szDefault ) ); } );
	}
	pMenu->addAction( tr( "Custom field…" ), this, [ this, path ] {
		const QString szKey = QInputDialog::getText( this, tr( "Add field" ), tr( "Key:" ) );
		if ( !szKey.trimmed().isEmpty() && !szKey.contains( u'"' ) )
		{
			SetField( path, szKey, {} );
		}
	} );
	pAdd->setMenu( pMenu );
	QHBoxLayout *pHeader = pCard->GetHeader();
	pHeader->addStretch();
	pHeader->addWidget( pAdd, 0, Qt::AlignBottom );
	{
		auto *pRemove = new QToolButton;
		pRemove->setObjectName( FieldName( path, QStringLiteral( "remove" ) ) );
		pRemove->setText( QStringLiteral( "✕" ) );
		pRemove->setToolTip( path.size() == 2 ? tr( "Delete this detail type" ) : path.size() == 3 ? tr( "Delete this group" )
																								   : tr( "Delete this entry" ) );
		pRemove->setAutoRaise( true );
		connect( pRemove, &QToolButton::clicked, this, [ this, path ] { RemoveNode( path ); } );
		pHeader->addWidget( pRemove, 0, Qt::AlignBottom );
	}
	QVBoxLayout *pLayout = pCard->GetBody();
	// Rows as the sound editor's: the key, its value, what the value means; the field's delete last.
	auto *pForm = new QGridLayout;
	pForm->setContentsMargins( 0, 0, 0, 0 );
	pForm->setHorizontalSpacing( 10 );
	pForm->setVerticalSpacing( 4 );
	pForm->setColumnStretch( 1, 1 );
	int nFields = 0;
	QFont meaningFont = pCard->font();
	meaningFont.setItalic( true );
	const QColor meaningColor = pCard->palette().color( QPalette::PlaceholderText );
	for ( std::size_t i = 0; i < pNode->GetChildren().size(); ++i )
	{
		const auto &pair = pNode->Child( i );
		if ( !pair.IsPair() )
		{
			continue;
		}
		const QString szKey = QString::fromStdString( pair.GetKey() );
		const QString szValue = QString::fromStdString( pair.GetValue() );
		const auto *pDef = m_Schema.Find( pair.GetKey(), static_cast<int>( path.size() ) );
		auto *pRow = new QWidget;
		auto *pRowLayout = new QHBoxLayout( pRow );
		pRowLayout->setContentsMargins( 0, 0, 0, 0 );
		const auto commit = [ this, path, i ]( const QString &szText ) {
			m_pDocument->Edit( tr( "Edit detail field" ), [ & ]( auto &document ) {
				if ( auto *pBlock = Node( document, path ); pBlock && i < pBlock->GetChildren().size() )
				{
					pBlock->Child( i ).SetValue( szText.toStdString() );
				}
			} );
		};
		const auto numbers = Numbers( pair.GetValue() );
		if ( pDef && ( pDef->m_szKind == "orientation" || pDef->m_szKind == "shape" ) )
		{
			auto *pBox = new QComboBox;
			if ( pDef->m_szKind == "shape" )
			{
				pBox->addItem( tr( "Cross" ), QStringLiteral( "cross" ) );
				pBox->addItem( tr( "Triangle" ), QStringLiteral( "tri" ) );
			}
			else
			{
				pBox->addItem( tr( "Fixed" ), QStringLiteral( "0" ) );
				pBox->addItem( tr( "Face camera" ), QStringLiteral( "1" ) );
				pBox->addItem( tr( "Face camera, stay vertical" ), QStringLiteral( "2" ) );
			}
			int nIndex = pBox->findData( szValue );
			if ( nIndex < 0 )
			{
				pBox->addItem( szValue, szValue );
				nIndex = pBox->count() - 1;
			}
			pBox->setCurrentIndex( nIndex );
			connect( pBox, &QComboBox::activated, this, [ pBox, commit ] { commit( pBox->currentData().toString() ); } );
			pBox->setObjectName( FieldName( path, szKey ) );
			pRowLayout->addWidget( pBox );
		}
		else if ( pDef && CInterfaceMode::Instance().IsSimple() && !numbers.empty() && pDef->m_szKind != "presence" && pDef->m_szKind != "model" )
		{
			QList<QDoubleSpinBox *> boxes;
			for ( std::size_t n = 0; n < numbers.size(); ++n )
			{
				auto *pBox = new CFloatSpin;
				pBox->setDecimals( 6 );
				pBox->setRange( -1e12, 1e12 );
				pBox->setValue( numbers[ n ] );
				pBox->setKeyboardTracking( false );
				pBox->setMinimumWidth( 80 );
				pBox->setMaximumWidth( numbers.size() == 1 ? 190 : 110 );
				if ( pDef->m_szKind == "positive" )
					pBox->setSuffix( tr( " /1M u²" ) );
				if ( pDef->m_szKind == "rect" && n < 5 )
				{
					const QStringList labels{ tr( "X " ), tr( "Y " ), tr( "W " ), tr( "H " ), tr( "Sheet " ) };
					pBox->setPrefix( labels[ static_cast<qsizetype>( n ) ] );
					if ( n == 4 )
					{
						pBox->setMinimumWidth( 115 );
						pBox->setMaximumWidth( 140 );
					}
				}
				if ( pDef->m_szKind == "size" && n < 4 )
				{
					const QStringList labels{ tr( "U " ), tr( "V " ), tr( "W " ), tr( "H " ) };
					pBox->setPrefix( labels[ static_cast<qsizetype>( n ) ] );
					if ( n >= 2 )
					{
						pBox->setSuffix( tr( " u" ) );
					}
				}
				if ( pDef->m_szUnits == "degrees" )
				{
					pBox->setSuffix( QStringLiteral( "°" ) );
				}
				pBox->setObjectName( FieldName( path, szKey ) + QString::number( n ) );
				pRowLayout->addWidget( pBox );
				boxes << pBox;
			}
			std::vector<double> initial;
			for ( auto *pBox : boxes )
			{
				initial.push_back( pBox->value() );
			}
			for ( auto *pBox : boxes )
			{
				connect( pBox, &QDoubleSpinBox::editingFinished, this, [ boxes, commit, numbers, initial ] {
					bool bChanged = false;
					QStringList values;
					for ( qsizetype n = 0; n < boxes.size(); ++n )
					{
						const bool bEdited = boxes[ n ]->value() != initial[ static_cast<std::size_t>( n ) ];
						bChanged |= bEdited;
						values << QString::number( bEdited ? boxes[ n ]->value() : numbers[ static_cast<std::size_t>( n ) ], 'g', 17 );
					}
					if ( bChanged )
					{
						commit( values.join( u' ' ) );
					}
				} );
			}
		}
		else
		{
			auto *pText = new QLineEdit( szValue );
			pText->setObjectName( FieldName( path, szKey ) );
			connect( pText, &QLineEdit::editingFinished, this, [ pText, commit ] { commit( pText->text() ); } );
			pRowLayout->addWidget( pText );
		}

		auto field = path;
		field.push_back( i );
		// An entry's world size, both sides at once: a percentage, back to 100 once applied.
		if ( pDef && pDef->m_szKind == "size" && numbers.size() == 4 )
		{
			auto *pScale = new CFloatSpin;
			pScale->setObjectName( FieldName( path, QStringLiteral( "scale" ) ) );
			pScale->setDecimals( 2 );
			pScale->setRange( 1, 10000 );
			pScale->setValue( 100 );
			pScale->setSingleStep( 10 );
			pScale->setPrefix( tr( "Scale " ) );
			pScale->setSuffix( QStringLiteral( " %" ) );
			pScale->setKeyboardTracking( false );
			pScale->setMaximumWidth( 130 );
			pScale->setToolTip( tr( "Scale the sprite's world width and height together (its sheet rectangle stays)" ) );
			connect( pScale, &QDoubleSpinBox::editingFinished, this, [ this, path, pScale ] {
				if ( pScale->value() != 100 )
				{
					// The edit makes the cards again, this box too: after it has finished.
					QTimer::singleShot( 0, this, [ this, path, flFactor = pScale->value() / 100 ] { ScaleSprite( path, flFactor ); } );
				}
			} );
			pRowLayout->addWidget( pScale );
		}
		// Number boxes keep their widths at the left; a text field takes the row.
		if ( !pRow->findChild<QLineEdit *>( QString{}, Qt::FindDirectChildrenOnly ) )
		{
			pRowLayout->addStretch();
		}
		auto *pRemove = new QToolButton;
		pRemove->setText( QStringLiteral( "✕" ) );
		pRemove->setToolTip( tr( "Remove field" ) );
		pRemove->setAutoRaise( true );
		connect( pRemove, &QToolButton::clicked, this, [ this, field ] { RemoveNode( field ); } );
		const QString szTip = szKey + ( pDef && !pDef->m_szUnits.empty() ? QStringLiteral( " — " ) + QString::fromStdString( pDef->m_szUnits ) : QString{} );
		pRow->setToolTip( szTip );
		// The name's right-click: copy and paste fields, or set this one on the blocks beside.
		auto *pLabel = new QLabel( pDef && CInterfaceMode::Instance().IsSimple() ? QString::fromStdString( pDef->m_szLabel ) : szKey );
		pLabel->setObjectName( FieldName( path, szKey ) + QStringLiteral( "/label" ) );
		pLabel->setToolTip( szTip + QStringLiteral( "\n" ) + tr( "Right-click to copy the field, or set it on the other entries" ) );
		for ( QWidget *pMenuOn : { static_cast<QWidget *>( pLabel ), pRow } )
		{
			pMenuOn->setContextMenuPolicy( Qt::CustomContextMenu );
			connect( pMenuOn, &QWidget::customContextMenuRequested, this, [ this, pMenuOn, field ]( const QPoint &at ) { ShowFieldMenu( field, pMenuOn->mapToGlobal( at ) ); } );
		}
		// What the value is in: the simple interface's boxes say so themselves.
		auto *pMeaning = new QLabel( pDef && !CInterfaceMode::Instance().IsSimple() ? QString::fromStdString( pDef->m_szUnits ) : QString{} );
		pMeaning->setFont( meaningFont );
		pMeaning->setStyleSheet( QStringLiteral( "color: %1;" ).arg( meaningColor.name() ) );
		const int nGridRow = nFields++;
		pForm->addWidget( pLabel, nGridRow, 0, Qt::AlignVCenter );
		pForm->addWidget( pRow, nGridRow, 1 );
		pForm->addWidget( pMeaning, nGridRow, 2, Qt::AlignVCenter );
		pForm->addWidget( pRemove, nGridRow, 3, Qt::AlignVCenter );
	}
	// The rows keep to the top when the entry's picture beside them is taller.
	if ( path.size() == 4 )
	{
		pForm->setRowStretch( nFields, 1 );
	}
	const bool bAnyField = nFields > 0;
	bool bAnyBlock = false;
	for ( const auto &child : pNode->GetChildren() )
		bAnyBlock |= child.IsBlock();
	if ( !bAnyField && !bAnyBlock )
	{
		auto *pEmpty = new QLabel( tr( "Empty. Use + to add fields or blocks." ) );
		pEmpty->setEnabled( false );
		pLayout->addWidget( pEmpty );
	}
	// An entry's sprite (or model) beside its fields.
	if ( path.size() == 4 )
	{
		auto *pBeside = new QHBoxLayout;
		pBeside->addLayout( pForm, 1 );
		pBeside->addWidget( EntryPicture( path ), 0, Qt::AlignTop );
		pLayout->addLayout( pBeside );
	}
	else
	{
		pLayout->addLayout( pForm );
	}
	for ( std::size_t i = 0; i < pNode->GetChildren().size(); ++i )
	{
		if ( pNode->Child( i ).IsBlock() )
		{
			auto child = path;
			child.push_back( i );
			pLayout->addWidget( BuildCard( child ) );
		}
	}
	return pCard;
}

//-----------------------------------------------------------------------------
// Purpose: Refresh mounted resources and the complete material reference index.
//-----------------------------------------------------------------------------
void CDetailEditor::SetContext( vt::material::Reader_t pfnRead, std::vector<std::string> materials, bool bHaveGameFiles )
{
	m_pfnRead = std::move( pfnRead );
	m_Context.m_pfnExists = bHaveGameFiles && m_pfnRead ? std::function<bool( std::string_view )>( [ this ]( std::string_view szPath ) { return m_pfnRead( szPath ).has_value(); } ) : std::function<bool( std::string_view )>{};
	m_Context.m_Uses = bHaveGameFiles && m_pfnRead ? std::optional( ScanMaterials( materials, m_pfnRead ) ) : std::nullopt;
	m_pPreview->SetReader( m_pfnRead );
	m_szGroundType.clear();
	FillGrounds();
	RestoreSpriteMaterial();
	LoadSheet();
}
//-----------------------------------------------------------------------------
// Purpose: Navigate from a material's detail type reference.
//-----------------------------------------------------------------------------
void CDetailEditor::SelectType( const QString &szName )
{
	for ( const auto &type : Types( m_pDocument->GetDocument() ) )
	{
		if ( QString::fromStdString( type.m_szName ).compare( szName, Qt::CaseInsensitive ) == 0 )
		{
			SelectNode( type.m_Path );
			return;
		}
	}
}
//-----------------------------------------------------------------------------
// Purpose: Synchronize selected cards and sprite rectangles.
//-----------------------------------------------------------------------------
void CDetailEditor::SelectNode( NodePath_t path )
{
	if ( path.size() < 2 || !Node( m_pDocument->GetDocument(), path ) )
	{
		return;
	}
	const bool bSameType = m_Selected.size() >= 2 && m_Selected[ 0 ] == path[ 0 ] && m_Selected[ 1 ] == path[ 1 ];
	m_Selected = std::move( path );
	auto *pCard = m_pCards->widget() ? dynamic_cast<CDetailCard *>( m_pCards->widget()->findChild<QGroupBox *>( FieldName( m_Selected, QStringLiteral( "card" ) ) ) ) : nullptr;
	// Within the type shown, and with its card there, the cards stay: a field being clicked into
	// keeps its box.
	if ( bSameType && !m_bQueued && pCard && pCard->m_Path == m_Selected )
	{
		ApplySelection();
		const QRect shown( m_pCards->widget()->mapFrom( m_pCards->viewport(), QPoint( 0, 0 ) ), m_pCards->viewport()->size() );
		if ( !shown.intersects( QRect( pCard->mapTo( m_pCards->widget(), QPoint( 0, 0 ) ), pCard->size() ) ) )
		{
			m_pCards->ensureVisible( 0, pCard->mapTo( m_pCards->widget(), QPoint( 0, 0 ) ).y(), 0, 12 );
		}
		return;
	}
	// Selection may originate in a card's button signal; keep that button alive until it returns.
	QueueRebuild();
	QTimer::singleShot( 0, this, [ this ] {
		if ( auto *pShown = m_pCards->widget()->findChild<QWidget *>( FieldName( m_Selected, QStringLiteral( "card" ) ) ) )
		{
			m_pCards->ensureVisible( 0, pShown->mapTo( m_pCards->widget(), QPoint( 0, 0 ) ).y(), 0, 12 );
		}
	} );
}
//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CDetailEditor::ApplySelection()
{
	for ( auto *pBox : m_pCards->widget()->findChildren<QGroupBox *>() )
	{
		auto *pCard = dynamic_cast<CDetailCard *>( pBox );
		if ( !pCard )
		{
			continue;
		}
		const bool bSelected = pCard->m_Path == m_Selected;
		if ( pCard->property( "selected" ).toBool() != bSelected )
		{
			pCard->SetSelected( bSelected );
		}
	}
	UpdateSheetRects();
	m_pPreview->SetScene( &m_pDocument->GetDocument(), NodePath_t( m_Selected.begin(), m_Selected.begin() + 2 ), m_Selected );
}
//-----------------------------------------------------------------------------
// Purpose: A block one level down goes inside the target; one at its level, before or after it;
//          a field, into it.
//-----------------------------------------------------------------------------
std::optional<CDetailEditor::Placement_t> CDetailEditor::PlaceAt( std::size_t nDepth, const NodePath_t &target, bool bAfter ) const
{
	const auto *pTarget = Node( m_pDocument->GetDocument(), target );
	if ( !pTarget || target.size() < 2 )
	{
		return std::nullopt;
	}
	if ( nDepth == 0 || target.size() + 1 == nDepth )
	{
		return Placement_t{ target, pTarget->GetChildren().size(), true };
	}
	if ( target.size() == nDepth )
	{
		return Placement_t{ NodePath_t( target.begin(), target.end() - 1 ), target.back() + ( bAfter ? 1 : 0 ), false };
	}
	return std::nullopt;
}
//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CDetailEditor::CanMove( const NodePath_t &from, const Placement_t &place )
{
	const bool bIntoItself = place.m_Parent.size() >= from.size() && std::equal( from.begin(), from.end(), place.m_Parent.begin() );
	const bool bSameSpot = NodePath_t( from.begin(), from.end() - 1 ) == place.m_Parent && ( place.m_nIndex == from.back() || place.m_nIndex == from.back() + 1 );
	return !bIntoItself && !bSameSpot;
}
//-----------------------------------------------------------------------------
// Purpose: Insert (or move) blocks where PlaceAt puts them, as one undo step, and select the first.
//-----------------------------------------------------------------------------
bool CDetailEditor::InsertNodes( std::vector<CNode> nodes, const NodePath_t &target, bool bAfter, std::optional<NodePath_t> moveFrom )
{
	if ( nodes.empty() )
	{
		return false;
	}
	if ( moveFrom )
	{
		nodes.resize( 1 );
	}
	const std::size_t nDepth = moveFrom ? moveFrom->size() : DepthOf( nodes.front() );
	const auto place = PlaceAt( nDepth, target, bAfter );
	if ( !place || ( moveFrom && !CanMove( *moveFrom, *place ) ) )
	{
		return false;
	}
	const bool bSameParent = moveFrom && NodePath_t( moveFrom->begin(), moveFrom->end() - 1 ) == place->m_Parent;
	NodePath_t selected;
	m_pDocument->Edit( moveFrom ? tr( "Move \"%1\"" ).arg( QString::fromStdString( nodes.front().GetKey() ) ) : tr( "Paste" ), [ & ]( auto &edited ) {
		auto *pParent = Node( edited, place->m_Parent );
		if ( !pParent )
		{
			return;
		}
		std::size_t nIndex = std::min( place->m_nIndex, pParent->GetChildren().size() );
		std::size_t nInserted = 0;
		for ( CNode &node : nodes )
		{
			if ( nDepth == 0 && node.IsPair() )
			{
				Set( edited, place->m_Parent, node.GetKey(), node.GetValue() );
				continue;
			}
			// Sibling names stay unique, as everywhere in the editor.
			if ( !bSameParent && pParent->Find( node.GetKey() ) )
			{
				std::string szBase = node.GetKey();
				while ( !szBase.empty() && std::isdigit( static_cast<unsigned char>( szBase.back() ) ) )
				{
					szBase.pop_back();
				}
				node.SetKey( UniqueName( *pParent, szBase.empty() ? "Copy" : szBase ) );
			}
			pParent->InsertChild( nIndex, std::move( node ) );
			if ( selected.empty() )
			{
				selected = place->m_Parent;
				selected.push_back( nIndex );
			}
			nIndex++;
			nInserted++;
		}
		if ( moveFrom && nInserted == 1 )
		{
			// The original, shifted by the insertion when it came after it; then the copy shifted
			// back when the original came before it.
			NodePath_t from = *moveFrom;
			const std::size_t nLevel = place->m_Parent.size();
			if ( from.size() > nLevel && std::equal( place->m_Parent.begin(), place->m_Parent.end(), from.begin() ) && from[ nLevel ] >= place->m_nIndex )
			{
				from[ nLevel ]++;
			}
			const NodePath_t fromParent( from.begin(), from.end() - 1 );
			if ( auto *pFromParent = Node( edited, fromParent ) )
			{
				pFromParent->RemoveChild( from.back() );
			}
			if ( selected.size() >= from.size() && std::equal( fromParent.begin(), fromParent.end(), selected.begin() ) && selected[ from.size() - 1 ] > from.back() )
			{
				selected[ from.size() - 1 ]--;
			}
		}
	} );
	SelectNode( selected.empty() ? place->m_Parent : selected );
	return true;
}
//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CDetailEditor::CopySelection()
{
	if ( const auto *pNode = m_Selected.size() >= 2 ? Node( m_pDocument->GetDocument(), m_Selected ) : nullptr )
	{
		CopyNodes( { *pNode } );
	}
}
//-----------------------------------------------------------------------------
// Purpose: Beside the selection when the pasted block is of its level, inside it when one below.
//-----------------------------------------------------------------------------
void CDetailEditor::PasteAtSelection()
{
	InsertNodes( PastedNodes(), m_Selected, true );
}
//-----------------------------------------------------------------------------
// Purpose: One field, or all of its block's, as KeyValues text that pastes onto any card.
//-----------------------------------------------------------------------------
void CDetailEditor::CopyField( const NodePath_t &field, bool bAll )
{
	const auto &document = m_pDocument->GetDocument();
	const auto *pField = field.size() >= 3 ? Node( document, field ) : nullptr;
	if ( !pField || !pField->IsPair() )
	{
		return;
	}
	if ( !bAll )
	{
		CopyNodes( { *pField } );
		return;
	}
	std::vector<CNode> fields;
	for ( const CNode &child : Node( document, NodePath_t( field.begin(), field.end() - 1 ) )->GetChildren() )
	{
		if ( child.IsPair() )
		{
			fields.push_back( child );
		}
	}
	CopyNodes( fields );
}
//-----------------------------------------------------------------------------
// Purpose: The blocks a field is spread to: its block's siblings, or every entry of its type.
//-----------------------------------------------------------------------------
namespace
{
std::vector<NodePath_t> SpreadTargets( const vt::kv1::CDocument &document, const NodePath_t &block, bool bWholeType )
{
	const auto inside = [ & ]( const NodePath_t &path, std::size_t nDepth ) { return std::equal( block.begin(), block.begin() + static_cast<std::ptrdiff_t>( nDepth ), path.begin() ); };
	std::vector<NodePath_t> targets;
	for ( const auto &type : Types( document ) )
	{
		if ( block.size() == 2 )
		{
			targets.push_back( type.m_Path );
			continue;
		}
		if ( !inside( type.m_Path, 2 ) )
		{
			continue;
		}
		for ( const auto &group : type.m_Groups )
		{
			if ( block.size() == 3 )
			{
				targets.push_back( group.m_Path );
				continue;
			}
			for ( const auto &entry : group.m_Entries )
			{
				if ( bWholeType || inside( entry.m_Path, 3 ) )
				{
					targets.push_back( entry.m_Path );
				}
			}
		}
	}
	std::erase( targets, block );
	return targets;
}
} // namespace
//-----------------------------------------------------------------------------
// Purpose: Set a field on the blocks beside its own, as one undo step.
//-----------------------------------------------------------------------------
void CDetailEditor::SpreadField( const NodePath_t &field, bool bWholeType )
{
	const auto &document = m_pDocument->GetDocument();
	const auto *pField = field.size() >= 3 ? Node( document, field ) : nullptr;
	if ( !pField || !pField->IsPair() )
	{
		return;
	}
	const auto targets = SpreadTargets( document, NodePath_t( field.begin(), field.end() - 1 ), bWholeType );
	if ( targets.empty() )
	{
		return;
	}
	const std::string szKey = pField->GetKey(), szValue = pField->GetValue();
	m_pDocument->Edit( tr( "Set %1 on %n block(s)", nullptr, static_cast<int>( targets.size() ) ).arg( QString::fromStdString( szKey ) ), [ & ]( auto &edited ) {
		for ( const auto &target : targets )
		{
			Set( edited, target, szKey, szValue );
		}
	} );
}
//-----------------------------------------------------------------------------
// Purpose: Scale an entry's world size about its origin; the sheet rectangle is left alone.
//-----------------------------------------------------------------------------
void CDetailEditor::ScaleSprite( const NodePath_t &path, double flFactor )
{
	const auto *pEntry = Node( m_pDocument->GetDocument(), path );
	const auto *pSize = pEntry ? pEntry->Find( "spritesize" ) : nullptr;
	auto size = pSize && pSize->IsPair() ? Numbers( pSize->GetValue() ) : std::vector<double>{};
	if ( size.size() != 4 || !( flFactor > 0 ) || flFactor == 1 )
	{
		return;
	}
	size[ 2 ] *= flFactor;
	size[ 3 ] *= flFactor;
	const QString szSize = QStringLiteral( "%1 %2 %3 %4" ).arg( size[ 0 ], 0, 'g', 12 ).arg( size[ 1 ], 0, 'g', 12 ).arg( size[ 2 ], 0, 'g', 12 ).arg( size[ 3 ], 0, 'g', 12 );
	m_pDocument->Edit( tr( "Scale sprite" ), [ & ]( auto &document ) { Set( document, path, "spritesize", szSize.toStdString() ); } );
}
//-----------------------------------------------------------------------------
// Purpose: Apply one field edit to the original KeyValues tokens.
//-----------------------------------------------------------------------------
void CDetailEditor::SetField( const NodePath_t &path, const QString &szKey, const QString &szValue )
{
	m_pDocument->Edit( tr( "Set %1" ).arg( szKey ), [ & ]( auto &document ) { Set( document, path, szKey.toStdString(), szValue.toStdString() ); } );
}
//-----------------------------------------------------------------------------
// Purpose: Make a unique detail type inside the file's wrapper.
//-----------------------------------------------------------------------------
void CDetailEditor::AddType()
{
	const QString szName = QInputDialog::getText( this, tr( "Add detail type" ), tr( "Name used by materials:" ) );
	if ( szName.trimmed().isEmpty() || szName.contains( u'"' ) )
	{
		return;
	}
	for ( const auto &type : Types( m_pDocument->GetDocument() ) )
	{
		if ( vt::kv1::EqualsIgnoreCase( type.m_szName, szName.toStdString() ) )
		{
			SelectType( szName );
			return;
		}
	}
	m_pDocument->Edit( tr( "Add detail type" ), [ & ]( auto &document ) {
		auto *pRoot = document.Find( "detail" );
		if ( !pRoot )
		{
			pRoot = &document.AppendRoot( CNode::MakeBlock( "detail" ) );
		}
		if ( !pRoot->IsBlock() )
		{
			return;
		}
		auto type = CNode::MakeBlock( szName.toStdString() );
		type.AppendChild( CNode::MakePair( "density", "1000" ) );
		auto group = CNode::MakeBlock( "Group1" );
		group.AppendChild( CNode::MakePair( "alpha", "1" ) );
		type.AppendChild( std::move( group ) );
		pRoot->AppendChild( std::move( type ) );
	} );
	SelectType( szName );
}
//-----------------------------------------------------------------------------
// Purpose: Add a group, sprite or model with editable starting values.
//-----------------------------------------------------------------------------
void CDetailEditor::AddBlock( const NodePath_t &parent, bool bModel )
{
	m_pDocument->Edit( tr( "Add detail block" ), [ & ]( auto &document ) {
		auto *pParent = Node( document, parent );
		if ( !pParent || !pParent->IsBlock() )
		{
			return;
		}
		auto block = CNode::MakeBlock( UniqueName( *pParent, parent.size() == 2 ? "Group" : bModel ? "Model"
																								   : "Sprite" ) );
		if ( parent.size() == 2 )
		{
			block.AppendChild( CNode::MakePair( "alpha", "1" ) );
		}
		else
		{
			block.AppendChild( CNode::MakePair( "amount", "1" ) );
			if ( bModel )
			{
				block.AppendChild( CNode::MakePair( "model", "models/props/example.mdl" ) );
			}
			else
			{
				block.AppendChild( CNode::MakePair( "sprite", "0 0 128 128 512" ) );
				block.AppendChild( CNode::MakePair( "spritesize", "0.5 0 16 16" ) );
				block.AppendChild( CNode::MakePair( "detailOrientation", "2" ) );
			}
		}
		m_Selected = parent;
		m_Selected.push_back( pParent->GetChildren().size() );
		pParent->AppendChild( std::move( block ) );
	} );
}
//-----------------------------------------------------------------------------
// Purpose: Remove exactly the selected token subtree as one undoable change.
//-----------------------------------------------------------------------------
void CDetailEditor::RemoveNode( const NodePath_t &path )
{
	if ( path.size() < 2 )
	{
		return;
	}
	auto parent = path;
	parent.pop_back();
	m_pDocument->Edit( tr( "Delete detail item" ), [ & ]( auto &document ) {
		if ( auto *pParent = Node( document, parent ); pParent && path.back() < pParent->GetChildren().size() )
		{
			pParent->RemoveChild( path.back() );
		}
	} );
	m_Selected = parent;
}
//-----------------------------------------------------------------------------
// Purpose: Rename a block without rewriting its body or allowing ambiguous siblings.
//-----------------------------------------------------------------------------
void CDetailEditor::RenameNode( const NodePath_t &path )
{
	const auto *pNode = Node( m_pDocument->GetDocument(), path );
	if ( !pNode )
	{
		return;
	}
	const QString szName = QInputDialog::getText( this, tr( "Rename" ), tr( "Name:" ), QLineEdit::Normal, QString::fromStdString( pNode->GetKey() ) );
	if ( szName.trimmed().isEmpty() || szName.contains( u'"' ) )
	{
		return;
	}
	auto parent = path;
	parent.pop_back();
	const auto *pParent = Node( m_pDocument->GetDocument(), parent );
	if ( const auto *pOther = pParent ? pParent->Find( szName.toStdString() ) : nullptr; pOther && pOther != pNode )
	{
		return;
	}
	m_pDocument->Edit( tr( "Rename detail item" ), [ & ]( auto &document ) { if ( auto *pTarget = Node(document,path) ) { pTarget->SetKey(szName.toStdString()); 
} } );
}
//-----------------------------------------------------------------------------
// Purpose: Expose the map's chosen detail sprite material without adding non-format keys.
//-----------------------------------------------------------------------------
QString CDetailEditor::GetSpriteMaterial() const
{
	return m_pMaterial->text().trimmed();
}
//-----------------------------------------------------------------------------
// Purpose: Change the preview's map context and load its sprite texture.
//-----------------------------------------------------------------------------
void CDetailEditor::SetSpriteMaterial( const QString &szMaterial )
{
	m_pMaterial->setText( szMaterial );
	LoadSheet();
	RememberSpriteMaterial();
}

//-----------------------------------------------------------------------------
// Purpose: The file this editor's sprite material is remembered under: where it is on disk,
//          else its path in the game; empty for a new file.
//-----------------------------------------------------------------------------
QString CDetailEditor::SpriteMaterialKey() const
{
	if ( !m_pDocument->GetDiskPath().empty() )
		return QDir::cleanPath( QString::fromStdString( vt::vfs::ToUtf8( m_pDocument->GetDiskPath() ) ) );
	return m_pDocument->GetGamePath().isEmpty() ? QString{} : QStringLiteral( "game:" ) + m_pDocument->GetGamePath().toLower();
}

//-----------------------------------------------------------------------------
// Purpose: The sprite material last used with this file kept, to come back when it opens again
//          (it isn't stored in detail.vbsp: the map names it).
//-----------------------------------------------------------------------------
void CDetailEditor::RememberSpriteMaterial()
{
	const QString szKey = SpriteMaterialKey();
	if ( szKey.isEmpty() )
		return;
	QSettings settings;
	QVariantMap remembered = settings.value( QLatin1String( SPRITE_MATERIALS_KEY ) ).toMap();
	remembered.insert( szKey, GetSpriteMaterial() );
	settings.setValue( QLatin1String( SPRITE_MATERIALS_KEY ), remembered );
	m_szMaterialFor = szKey;
}

//-----------------------------------------------------------------------------
// Purpose: The sprite material last used with this file put back, once for each file (a save
//          under another name carries the one in use over to it).
//-----------------------------------------------------------------------------
void CDetailEditor::RestoreSpriteMaterial()
{
	const QString szKey = SpriteMaterialKey();
	if ( szKey.isEmpty() || szKey == m_szMaterialFor )
		return;
	const bool bFirst = m_szMaterialFor.isEmpty();
	m_szMaterialFor = szKey;
	const QString szRemembered = QSettings{}.value( QLatin1String( SPRITE_MATERIALS_KEY ) ).toMap().value( szKey ).toString();
	if ( bFirst && !szRemembered.isEmpty() )
		m_pMaterial->setText( szRemembered );
	else if ( !bFirst )
		RememberSpriteMaterial();
}
//-----------------------------------------------------------------------------
// Purpose: Load the chosen material's base texture through the active resource reader.
//-----------------------------------------------------------------------------
void CDetailEditor::LoadSheet()
{
	QString szMaterial = GetSpriteMaterial();
	if ( szMaterial.startsWith( QStringLiteral( "materials/" ), Qt::CaseInsensitive ) )
	{
		szMaterial.remove( 0, 10 );
	}
	if ( szMaterial.endsWith( QStringLiteral( ".vmt" ), Qt::CaseInsensitive ) )
	{
		szMaterial.chop( 4 );
	}
	m_pMaterial->setText( szMaterial );
	m_Context.m_szMaterial = szMaterial.toStdString();
	m_szTexturePath.clear();
	QImage image;
	if ( m_pfnRead )
	{
		const auto bytes = m_pfnRead( "materials/" + szMaterial.toStdString() + ".vmt" );
		if ( bytes )
		{
			const auto material = vt::material::ParseMaterial( std::string_view( reinterpret_cast<const char *>( bytes->data() ), bytes->size() ), m_pfnRead );
			if ( material && !material->Value( "$basetexture" ).empty() )
			{
				m_szTexturePath = QString::fromStdString( vt::material::TexturePath( material->Value( "$basetexture" ) ) );
				if ( const auto texture = m_pfnRead( m_szTexturePath.toStdString() ) )
				{
					if ( auto decoded = DecodeImageFile( m_szTexturePath, *texture ) )
					{
						image = ToQImage( *decoded );
					}
				}
			}
		}
	}
	if ( image.isNull() && m_PackedImages.contains( szMaterial ) )
	{
		image = m_PackedImages.at( szMaterial );
		m_szTexturePath = QString::fromStdString( vt::material::TexturePath( szMaterial.toStdString() ) );
	}
	m_pSheet->SetImage( image );
	m_pPreview->SetSheet( image );
	UpdateSheetRects();
	// The entries' pictures come from the sheet.
	QueueRebuild();
	Check();
}
//-----------------------------------------------------------------------------
// Purpose: Display every sprite rectangle using its own declared square coordinate scale.
//-----------------------------------------------------------------------------
void CDetailEditor::UpdateSheetRects()
{
	m_pSheet->m_Rects.clear();
	m_pSheet->m_Selected = m_Selected;
	m_pDuplicate->setEnabled( m_Selected.size() >= 2 && Node( m_pDocument->GetDocument(), m_Selected ) );
	const auto size = m_pSheet->GetImage().size();
	for ( const auto &type : Types( m_pDocument->GetDocument() ) )
	{
		for ( const auto &group : type.m_Groups )
		{
			for ( const auto &entry : group.m_Entries )
			{
				if ( !entry.m_Sprite || ( *entry.m_Sprite )[ 4 ] <= 0 )
				{
					continue;
				}
				const auto &r = *entry.m_Sprite;
				if ( r[ 0 ] < 0 || r[ 1 ] < 0 || r[ 2 ] <= 0 || r[ 3 ] <= 0 || r[ 0 ] + r[ 2 ] > r[ 4 ] || r[ 1 ] + r[ 3 ] > r[ 4 ] )
				{
					continue;
				}
				m_pSheet->m_Rects.push_back( { entry.m_Path, QRectF( r[ 0 ] / r[ 4 ] * size.width(), r[ 1 ] / r[ 4 ] * size.height(), r[ 2 ] / r[ 4 ] * size.width(), r[ 3 ] / r[ 4 ] * size.height() ) } );
			}
		}
	}
	m_pSheet->update();
}
//-----------------------------------------------------------------------------
// Purpose: Convert a pixel selection to square sheet coordinates; resize world dimensions together.
//-----------------------------------------------------------------------------
void CDetailEditor::SetSpriteRect( const NodePath_t &path, const QRectF &rect )
{
	const auto *pNode = Node( m_pDocument->GetDocument(), path );
	const auto values = path.size() == 4 && pNode ? SpriteValues( *pNode, rect ) : std::nullopt;
	if ( !values )
	{
		return;
	}
	m_pDocument->Edit( tr( "Set sprite rectangle and size" ), [ & ]( auto &document ) {
		Set( document, path, "sprite", values->first );
		Set( document, path, "spritesize", values->second );
	} );
}
//-----------------------------------------------------------------------------
// Purpose: Convert a pixel selection to square sheet coordinates; resize world dimensions together.
//-----------------------------------------------------------------------------
std::optional<std::pair<std::string, std::string>> CDetailEditor::SpriteValues( const CNode &node, const QRectF &rect ) const
{
	const auto size = m_pSheet->GetImage().size();
	if ( size.isEmpty() || !node.Find( "sprite" ) || rect.isEmpty() )
	{
		return std::nullopt;
	}
	const auto clipped = rect.intersected( QRectF( QPointF( 0, 0 ), QSizeF( size ) ) );
	if ( clipped.isEmpty() )
	{
		return std::nullopt;
	}
	const auto oldRect = Numbers( node.Find( "sprite" )->GetValue() );
	const auto *pSize = node.Find( "spritesize" );
	const auto oldSize = pSize ? Numbers( pSize->GetValue() ) : std::vector<double>{};
	const double flHeight = clipped.height() / size.height() * size.width();
	const double flY = clipped.y() / size.height() * size.width();
	const QString szRect = QStringLiteral( "%1 %2 %3 %4 %5" ).arg( clipped.x(), 0, 'g', 12 ).arg( flY, 0, 'g', 12 ).arg( clipped.width(), 0, 'g', 12 ).arg( flHeight, 0, 'g', 12 ).arg( size.width() );
	double flWidthUnits = clipped.width(), flHeightUnits = clipped.height();
	if ( oldSize.size() == 4 && oldRect.size() == 5 && oldRect[ 2 ] > 0 && oldRect[ 3 ] > 0 && oldRect[ 4 ] > 0 )
	{
		flWidthUnits = oldSize[ 2 ] * ( clipped.width() / size.width() ) / ( oldRect[ 2 ] / oldRect[ 4 ] );
		flHeightUnits = oldSize[ 3 ] * ( clipped.height() / size.height() ) / ( oldRect[ 3 ] / oldRect[ 4 ] );
	}
	const QString szSize = QStringLiteral( "%1 %2 %3 %4" ).arg( oldSize.size() == 4 ? oldSize[ 0 ] : .5 ).arg( oldSize.size() == 4 ? oldSize[ 1 ] : 0 ).arg( flWidthUnits, 0, 'g', 12 ).arg( flHeightUnits, 0, 'g', 12 );
	return std::pair{ szRect.toStdString(), szSize.toStdString() };
}
//-----------------------------------------------------------------------------
// Purpose: The sheet rectangles of the entries at or under path, with the path after it.
//-----------------------------------------------------------------------------
namespace
{
std::vector<std::pair<NodePath_t, QRectF>> RectsUnder( const std::vector<CDetailSheet::Rect_t> &rects, const NodePath_t &path )
{
	std::vector<std::pair<NodePath_t, QRectF>> under;
	for ( const auto &entry : rects )
	{
		if ( entry.m_Path.size() >= path.size() && std::equal( path.begin(), path.end(), entry.m_Path.begin() ) )
		{
			under.emplace_back( NodePath_t( entry.m_Path.begin() + static_cast<std::ptrdiff_t>( path.size() ), entry.m_Path.end() ), entry.m_Rect );
		}
	}
	return under;
}
} // namespace
//-----------------------------------------------------------------------------
// Purpose: Copy a type, group or entry next to itself, its sprites moved by delta or beside it.
//-----------------------------------------------------------------------------
void CDetailEditor::DuplicateNode( const NodePath_t &path, std::optional<QPointF> delta )
{
	const auto &document = m_pDocument->GetDocument();
	if ( path.size() < 2 || !Node( document, path ) )
	{
		return;
	}
	const auto under = RectsUnder( m_pSheet->m_Rects, path );
	if ( !delta )
	{
		// Beside the original's sprites: to their right, else below them, else on top of them.
		delta = QPointF{};
		if ( !under.empty() )
		{
			QRectF bounds = under.front().second;
			for ( const auto &[ rest, rect ] : under )
			{
				bounds = bounds.united( rect );
			}
			const QRectF sheet( m_pSheet->GetImage().rect() );
			if ( sheet.contains( bounds.translated( bounds.width(), 0 ) ) )
			{
				delta = QPointF( bounds.width(), 0 );
			}
			else if ( sheet.contains( bounds.translated( 0, bounds.height() ) ) )
			{
				delta = QPointF( 0, bounds.height() );
			}
		}
	}
	// The copies' sprite values, worked out from the originals (the same text).
	std::vector<std::pair<NodePath_t, std::pair<std::string, std::string>>> values;
	for ( const auto &[ rest, rect ] : under )
	{
		NodePath_t original = path;
		original.insert( original.end(), rest.begin(), rest.end() );
		if ( const auto *pEntry = Node( document, original ); pEntry && !delta->isNull() )
		{
			if ( auto value = SpriteValues( *pEntry, rect.translated( *delta ) ) )
			{
				values.emplace_back( rest, std::move( *value ) );
			}
		}
	}
	const NodePath_t parent( path.begin(), path.end() - 1 );
	NodePath_t copy = parent;
	copy.push_back( path.back() + 1 );
	const QString szName = QString::fromStdString( Node( document, path )->GetKey() );
	m_pDocument->Edit( tr( "Duplicate \"%1\"" ).arg( szName ), [ & ]( auto &edited ) {
		auto *pParent = Node( edited, parent );
		const auto *pOriginal = Node( edited, path );
		if ( !pParent || !pOriginal )
		{
			return;
		}
		CNode duplicate = *pOriginal;
		std::string szBase = duplicate.GetKey();
		while ( !szBase.empty() && std::isdigit( static_cast<unsigned char>( szBase.back() ) ) )
		{
			szBase.pop_back();
		}
		duplicate.SetKey( UniqueName( *pParent, szBase.empty() ? "Copy" : szBase ) );
		pParent->InsertChild( copy.back(), std::move( duplicate ) );
		for ( const auto &[ rest, value ] : values )
		{
			NodePath_t target = copy;
			target.insert( target.end(), rest.begin(), rest.end() );
			Set( edited, target, "sprite", value.first );
			Set( edited, target, "spritesize", value.second );
		}
	} );
	SelectNode( copy );
}
//-----------------------------------------------------------------------------
// Purpose: Move all the sprites of a type, group or entry together.
//-----------------------------------------------------------------------------
void CDetailEditor::MoveSprites( const NodePath_t &path, QPointF delta )
{
	const auto &document = m_pDocument->GetDocument();
	std::vector<std::pair<NodePath_t, std::pair<std::string, std::string>>> values;
	for ( const auto &[ rest, rect ] : RectsUnder( m_pSheet->m_Rects, path ) )
	{
		NodePath_t entry = path;
		entry.insert( entry.end(), rest.begin(), rest.end() );
		if ( const auto *pEntry = Node( document, entry ) )
		{
			if ( auto value = SpriteValues( *pEntry, rect.translated( delta ) ) )
			{
				values.emplace_back( entry, std::move( *value ) );
			}
		}
	}
	if ( values.empty() || delta.isNull() )
	{
		return;
	}
	m_pDocument->Edit( tr( "Move sprites" ), [ & ]( auto &edited ) {
		for ( const auto &[ entry, value ] : values )
		{
			Set( edited, entry, "sprite", value.first );
			Set( edited, entry, "spritesize", value.second );
		}
	} );
}
//-----------------------------------------------------------------------------
// Purpose: List syntax, value and resource issues, with paths back to their cards.
//-----------------------------------------------------------------------------
void CDetailEditor::Check()
{
	m_Issues = Lint( m_pDocument->GetDocument(), m_Schema, m_Context );
	m_pMessages->clear();
	for ( const auto &diagnostic : m_pDocument->GetParseDiagnostics() )
	{
		new QTreeWidgetItem( m_pMessages, { tr( "Line %1" ).arg( diagnostic.m_nLine ), QString::fromStdString( diagnostic.m_szMessage ) } );
	}
	for ( const auto &issue : m_Issues )
	{
		QStringList names;
		NodePath_t path;
		for ( const auto n : issue.m_Path )
		{
			path.push_back( n );
			if ( path.size() > 1 )
			{
				if ( const auto *pNode = Node( m_pDocument->GetDocument(), path ) )
				{
					names << QString::fromStdString( pNode->GetKey() );
				}
			}
		}
		auto *pItem = new QTreeWidgetItem( m_pMessages, { names.join( QStringLiteral( " / " ) ), QString::fromStdString( issue.m_szMessage ) } );
		pItem->setData( 0, Qt::UserRole, PathData( issue.m_Path ) );
	}
	if ( !m_szTexturePath.isEmpty() && m_pSheet->GetImage().isNull() )
	{
		new QTreeWidgetItem( m_pMessages, { {}, tr( "Cannot load sprite texture: %1" ).arg( m_szTexturePath ) } );
	}
	const int nMessages = m_pMessages->topLevelItemCount();
	m_pIssueCount->setText( nMessages == 1 ? tr( "1 message" ) : tr( "%1 messages" ).arg( nMessages ) );
}
//-----------------------------------------------------------------------------
// Purpose: Pack pictures into a new texture and add their rectangles in one undo step.
//-----------------------------------------------------------------------------
bool CDetailEditor::PackPictures( const NodePath_t &group, const std::map<std::string, vt::texture::CImage> &pictures, const QString &szMaterial, QString *pError )
{
	const auto szNormalized = QString::fromStdString( vt::vfs::NormalizePath( szMaterial.toStdString() ) );
	if ( szNormalized.isEmpty() || szNormalized != szMaterial || szMaterial.startsWith( u'/' ) || szMaterial.contains( u':' ) || szMaterial.contains( u'"' ) || szMaterial.contains( QStringLiteral( ".." ) ) || szMaterial.endsWith( u".vmt" ) || szMaterial.endsWith( u".vtf" ) || szMaterial.startsWith( u"materials/" ) )
	{
		if ( pError )
		{
			*pError = tr( "Use a material path without materials/ or a file extension." );
		}
		return false;
	}
	if ( m_PackedImages.contains( szMaterial ) || ( m_pfnRead && ( m_pfnRead( "materials/" + szMaterial.toStdString() + ".vmt" ) || m_pfnRead( "materials/" + szMaterial.toStdString() + ".vtf" ) ) ) )
	{
		if ( pError )
		{
			*pError = tr( "Choose an unused material name for the new sheet." );
		}
		return false;
	}
	const auto *pGroup = Node( m_pDocument->GetDocument(), group );
	if ( group.size() != 3 || !pGroup || !pGroup->IsBlock() || pictures.empty() )
	{
		return false;
	}
	struct PackedEntry_t
	{
		NodePath_t m_Path;
		vt::texture::CImage m_Image;
	};
	std::vector<PackedEntry_t> entries;
	const QImage &sheet = m_pSheet->GetImage();
	for ( const auto &type : Types( m_pDocument->GetDocument() ) )
	{
		for ( const auto &oldGroup : type.m_Groups )
		{
			for ( const auto &entry : oldGroup.m_Entries )
			{
				const auto *pEntry = Node( m_pDocument->GetDocument(), entry.m_Path );
				if ( !pEntry->Find( "sprite" ) )
				{
					continue;
				}
				if ( sheet.isNull() || !entry.m_Sprite || ( *entry.m_Sprite )[ 4 ] <= 0 )
				{
					if ( pError )
					{
						*pError = tr( "Load the current sprite sheet and correct its rectangles before repacking existing entries." );
					}
					return false;
				}
				const auto &r = *entry.m_Sprite;
				if ( r[ 0 ] < 0 || r[ 1 ] < 0 || r[ 2 ] <= 0 || r[ 3 ] <= 0 || r[ 0 ] + r[ 2 ] > r[ 4 ] || r[ 1 ] + r[ 3 ] > r[ 4 ] )
				{
					if ( pError )
					{
						*pError = tr( "An existing sprite rectangle lies outside the sheet." );
					}
					return false;
				}
				const QRect area = QRectF( r[ 0 ] / r[ 4 ] * sheet.width(), r[ 1 ] / r[ 4 ] * sheet.height(), r[ 2 ] / r[ 4 ] * sheet.width(), r[ 3 ] / r[ 4 ] * sheet.height() ).toAlignedRect();
				if ( area.isEmpty() || !sheet.rect().contains( area ) )
				{
					if ( pError )
					{
						*pError = tr( "An existing sprite rectangle lies outside the sheet." );
					}
					return false;
				}
				entries.push_back( { entry.m_Path, FromQImage( sheet.copy( area ) ) } );
			}
		}
	}
	for ( const auto &[ szName, picture ] : pictures )
	{
		(void)szName;
		entries.push_back( { {}, picture } );
	}
	vt::texture::CMks mks;
	std::map<std::string, vt::texture::CImage> allPictures;
	for ( std::size_t i = 0; i < entries.size(); ++i )
	{
		const auto szName = std::to_string( i );
		mks.m_Sequences.push_back( { static_cast<int>( i ), false, { { { szName }, 1 } } } );
		allPictures.emplace( szName, entries[ i ].m_Image );
	}
	std::string szError;
	const auto packed = vt::texture::PackSheet( mks, allPictures, &szError );
	if ( !packed )
	{
		if ( pError )
		{
			*pError = QString::fromStdString( szError );
		}
		return false;
	}
	// Stock clients use the default detail material's aspect ratio for custom sheets too.
	QSize reference = sheet.isNull() ? QSize( 1, 1 ) : sheet.size();
	if ( m_pfnRead )
	{
		if ( const auto materialBytes = m_pfnRead( "materials/detail/detailsprites.vmt" ) )
		{
			const auto material = vt::material::ParseMaterial( std::string_view( reinterpret_cast<const char *>( materialBytes->data() ), materialBytes->size() ), m_pfnRead );
			if ( material )
			{
				if ( const auto textureBytes = m_pfnRead( vt::material::TexturePath( material->Value( "$basetexture" ) ) ) )
				{
					if ( const auto image = DecodeImageFile( QStringLiteral( "sheet.vtf" ), *textureBytes ) )
					{
						reference = QSize( image->m_nWidth, image->m_nHeight );
					}
				}
			}
		}
	}
	int nWidth = packed->m_Atlas.m_nWidth, nHeight = packed->m_Atlas.m_nHeight;
	while ( static_cast<long long>( nWidth ) * reference.height() != static_cast<long long>( nHeight ) * reference.width() && nWidth <= 8192 && nHeight <= 8192 )
	{
		if ( static_cast<long long>( nWidth ) * reference.height() < static_cast<long long>( nHeight ) * reference.width() )
		{
			nWidth *= 2;
		}
		else
		{
			nHeight *= 2;
		}
	}
	if ( nWidth > 8192 || nHeight > 8192 )
	{
		if ( pError )
		{
			*pError = tr( "The packed sheet cannot fit the game's detail texture aspect ratio within 8192 pixels." );
		}
		return false;
	}
	vt::texture::CImage atlas( nWidth, nHeight );
	for ( int y = 0; y < packed->m_Atlas.m_nHeight; ++y )
	{
		std::copy_n( packed->m_Atlas.Pixel( 0, y ), static_cast<std::size_t>( packed->m_Atlas.m_nWidth ) * 4, atlas.Pixel( 0, y ) );
	}
	vt::texture::BuildOptions_t options;
	options.m_nResize = vt::texture::ResizeMode_t::RESIZE_KEEP;
	options.m_nAlphaFormat = vt::texture::VtfFormat_t::DXT5;
	const std::vector<vt::texture::SourceImage_t> sources{ { atlas, {} } };
	const auto bytes = vt::texture::BuildVtf( sources, options, &szError );
	if ( bytes.empty() )
	{
		if ( pError )
		{
			*pError = QString::fromStdString( szError );
		}
		return false;
	}
	const QString szBefore = GetSpriteMaterial();
	m_PackedImages[ szMaterial ] = ToQImage( atlas );
	const auto pfnPack = [ & ]( vt::kv1::CDocument &document ) {
		auto *pTarget = Node( document, group );
		for ( std::size_t i = 0; i < entries.size(); ++i )
		{
			const auto &r = packed->m_Sheet.m_Sequences[ i ].m_Frames.front().m_Rect;
			const int x = static_cast<int>( std::lround( r[ 0 ] * packed->m_Atlas.m_nWidth ) );
			const int y = static_cast<int>( std::lround( r[ 1 ] * packed->m_Atlas.m_nHeight ) );
			const auto &picture = entries[ i ].m_Image;
			const double flYScale = static_cast<double>( nWidth ) / nHeight;
			const auto szRect = QStringLiteral( "%1 %2 %3 %4 %5" ).arg( x ).arg( y * flYScale, 0, 'g', 12 ).arg( picture.m_nWidth ).arg( picture.m_nHeight * flYScale, 0, 'g', 12 ).arg( nWidth ).toStdString();
			if ( !entries[ i ].m_Path.empty() )
			{
				Set( document, entries[ i ].m_Path, "sprite", szRect );
				continue;
			}
			auto entry = CNode::MakeBlock( UniqueName( *pTarget, "Sprite" ) );
			entry.AppendChild( CNode::MakePair( "sprite", szRect ) );
			entry.AppendChild( CNode::MakePair( "spritesize", QStringLiteral( "0.5 0 %1 %2" ).arg( picture.m_nWidth / 8.0 ).arg( picture.m_nHeight / 8.0 ).toStdString() ) );
			// Adding art must not change the existing distribution silently.
			entry.AppendChild( CNode::MakePair( "amount", "0" ) );
			entry.AppendChild( CNode::MakePair( "detailOrientation", "2" ) );
			m_Selected = group;
			m_Selected.push_back( pTarget->GetChildren().size() );
			pTarget->AppendChild( std::move( entry ) );
		}
	};
	m_pDocument->Edit( tr( "Pack detail pictures" ), pfnPack, [ this, szBefore, szMaterial ]( bool bRedo ) { SetSpriteMaterial( bRedo ? szMaterial : szBefore ); } );
	emit PackedTexture( szMaterial, bytes );
	return true;
}
//-----------------------------------------------------------------------------
// Purpose: Gather picture inputs and name the new map sprite material before packing.
//-----------------------------------------------------------------------------
void CDetailEditor::ChoosePictures()
{
	auto group = m_Selected;
	if ( group.size() == 4 )
	{
		group.pop_back();
	}
	if ( group.size() != 3 )
	{
		QMessageBox::information( this, tr( "Pack pictures" ), tr( "Select a group or an entry first." ) );
		return;
	}
	const auto files = AskOpenFiles( this, tr( "Pack detail pictures" ), {}, tr( "Pictures (*.png *.tga *.jpg *.bmp *.vtf);;All files (*)" ) );
	if ( files.isEmpty() )
	{
		return;
	}
	QString szMaterial = QInputDialog::getText( this, tr( "New sprite material" ), tr( "Material path, without materials/ or .vmt:" ), QLineEdit::Normal, QStringLiteral( "detail/customdetails" ) );
	szMaterial = QString::fromStdString( vt::vfs::NormalizePath( szMaterial.trimmed().toStdString() ) );
	if ( szMaterial.isEmpty() || szMaterial.contains( QStringLiteral( ".." ) ) || szMaterial.contains( u'"' ) || szMaterial.startsWith( u'/' ) || szMaterial.contains( u':' ) )
	{
		return;
	}
	std::map<std::string, vt::texture::CImage> pictures;
	for ( const auto &szFile : files )
	{
		QString szError;
		auto image = ReadImageFile( szFile, &szError );
		if ( !image )
		{
			QMessageBox::warning( this, tr( "Cannot read picture" ), szError );
			return;
		}
		pictures.emplace( szFile.toStdString(), std::move( *image ) );
	}
	QString szError;
	if ( !PackPictures( group, pictures, szMaterial, &szError ) )
	{
		QMessageBox::warning( this, tr( "Cannot pack pictures" ), szError );
	}
}

//-----------------------------------------------------------------------------
// Purpose: The right side: the sprite sheet or the 3D preview.
//-----------------------------------------------------------------------------
void CDetailEditor::ShowPreview( bool b3d )
{
	m_pRight->setCurrentWidget( b3d ? static_cast<QWidget *>( m_pPreview ) : m_pSheet );
	( b3d ? m_p3dButton : m_pSheetButton )->setChecked( true );
}

//-----------------------------------------------------------------------------
// Purpose: The material the 3D preview's ground is drawn in, with its picture below the list.
//-----------------------------------------------------------------------------
void CDetailEditor::SetGround( const QString &szMaterial )
{
	QString szName = szMaterial.trimmed();
	if ( szName.startsWith( QStringLiteral( "materials/" ), Qt::CaseInsensitive ) )
	{
		szName.remove( 0, 10 );
	}
	if ( szName.endsWith( QStringLiteral( ".vmt" ), Qt::CaseInsensitive ) )
	{
		szName.chop( 4 );
	}
	if ( m_pGround->currentText() != szName )
	{
		m_pGround->setEditText( szName );
	}
	m_pPreview->SetGround( szName );
	const QImage picture = m_pPreview->GetGroundPicture();
	m_pGroundPicture->setPixmap( picture.isNull() ? QPixmap{} : QPixmap::fromImage( picture.scaled( 96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation ) ) );
	m_pGroundPicture->setText( picture.isNull() && !szName.isEmpty() ? tr( "can't read it" ) : QString{} );
}

//-----------------------------------------------------------------------------
// Purpose: The ground list: the materials that use the picked type. The first is used until one
//          is picked by hand.
//-----------------------------------------------------------------------------
void CDetailEditor::FillGrounds()
{
	const NodePath_t typePath = m_Selected.size() >= 2 ? NodePath_t{ m_Selected[ 0 ], m_Selected[ 1 ] } : NodePath_t{};
	const auto *pType = typePath.empty() ? nullptr : Node( m_pDocument->GetDocument(), typePath );
	const QString szType = pType ? QString::fromStdString( pType->GetKey() ).toLower() : QString{};
	if ( szType == m_szGroundType )
	{
		return;
	}
	m_szGroundType = szType;
	std::vector<Choice_t> choices;
	if ( m_Context.m_Uses )
	{
		if ( const auto it = m_Context.m_Uses->find( vt::vfs::NormalizePath( szType.toStdString() ) ); it != m_Context.m_Uses->end() )
		{
			for ( const std::string &szFile : it->second )
			{
				QString szName = QString::fromStdString( szFile );
				szName.remove( 0, szName.startsWith( QStringLiteral( "materials/" ) ) ? 10 : 0 );
				szName.chop( szName.endsWith( QStringLiteral( ".vmt" ) ) ? 4 : 0 );
				choices.push_back( { szName, tr( "uses %1" ).arg( szType ) } );
			}
		}
	}
	const QString szKept = m_pGround->currentText();
	auto *pModel = qobject_cast<QStandardItemModel *>( m_pGround->model() );
	pModel->removeRows( 0, pModel->rowCount() );
	for ( const Choice_t &choice : choices )
	{
		auto *pMeaning = new QStandardItem( choice.m_szMeaning );
		pMeaning->setEnabled( false );
		pModel->appendRow( { new QStandardItem( choice.m_szValue ), pMeaning } );
	}
	m_pGround->setCurrentIndex( -1 );
	m_pGround->setEditText( szKept );
	if ( !m_bGroundChosen )
	{
		SetGround( choices.empty() ? QString{} : choices.front().m_szValue );
	}
}

//-----------------------------------------------------------------------------
// Purpose: An entry's sprite as cut from the sheet, with its name and size; or its model.
//-----------------------------------------------------------------------------
QWidget *CDetailEditor::EntryPicture( const NodePath_t &path )
{
	auto *pBox = new QWidget;
	pBox->setObjectName( FieldName( path, QStringLiteral( "picture" ) ) );
	auto *pBoxLayout = new QVBoxLayout( pBox );
	pBoxLayout->setContentsMargins( 0, 0, 0, 0 );
	auto *pPicture = new QLabel;
	pPicture->setFixedSize( 128, 128 );
	pPicture->setAlignment( Qt::AlignCenter );
	pPicture->setFrameShape( QFrame::StyledPanel );
	auto *pCaption = new QLabel;
	pCaption->setAlignment( Qt::AlignCenter );
	pCaption->setWordWrap( true );
	pCaption->setMaximumWidth( 128 );
	pBoxLayout->addWidget( pPicture );
	pBoxLayout->addWidget( pCaption );
	const auto *pEntry = Node( m_pDocument->GetDocument(), path );
	if ( !pEntry )
	{
		return pBox;
	}
	QString szCaption = QStringLiteral( "<b>%1</b>" ).arg( QString::fromStdString( pEntry->GetKey() ).toHtmlEscaped() );
	if ( const auto *pModel = pEntry->Find( "model" ); pModel && pModel->IsPair() )
	{
		pPicture->setText( tr( "model" ) );
		const QString szModel = QString::fromStdString( pModel->GetValue() );
		pPicture->setText( QStringLiteral( "<a href='model'>%1</a>" ).arg( tr( "Open Model" ) ) );
		connect( pPicture, &QLabel::linkActivated, this, [ this, szModel ] { emit OpenModelRequested( szModel ); } );
		pCaption->setText( szCaption + QStringLiteral( "<br>" ) + QFileInfo{ QString::fromStdString( pModel->GetValue() ) }.fileName().toHtmlEscaped() );
		pCaption->setToolTip( QString::fromStdString( pModel->GetValue() ) );
		return pBox;
	}
	if ( const auto *pSize = pEntry->Find( "spritesize" ); pSize && pSize->IsPair() )
	{
		if ( const auto size = Numbers( pSize->GetValue() ); size.size() == 4 )
		{
			szCaption += tr( " · %1 × %2 units" ).arg( size[ 2 ] ).arg( size[ 3 ] );
		}
	}
	pCaption->setText( szCaption );
	// Over the checkerboard, so see-through parts show as they are.
	const auto *pSprite = pEntry->Find( "sprite" );
	const auto rect = pSprite && pSprite->IsPair() ? Numbers( pSprite->GetValue() ) : std::vector<double>{};
	const QImage &sheet = m_pSheet->GetImage();
	const QRect area = rect.size() == 5 && rect[ 4 ] > 0 && !sheet.isNull()
		? QRectF( rect[ 0 ] / rect[ 4 ] * sheet.width(), rect[ 1 ] / rect[ 4 ] * sheet.height(), rect[ 2 ] / rect[ 4 ] * sheet.width(), rect[ 3 ] / rect[ 4 ] * sheet.height() ).toAlignedRect().intersected( sheet.rect() )
		: QRect{};
	if ( area.isEmpty() )
	{
		pPicture->setText( sheet.isNull() ? tr( "no sheet" ) : tr( "no sprite" ) );
		return pBox;
	}
	const QImage cut = sheet.copy( area ).scaled( 124, 124, Qt::KeepAspectRatio, Qt::SmoothTransformation );
	QPixmap shown( cut.size() );
	QPainter painter( &shown );
	for ( int y = 0; y < shown.height(); y += 8 )
	{
		for ( int x = 0; x < shown.width(); x += 8 )
		{
			painter.fillRect( x, y, 8, 8, ( x / 8 + y / 8 ) % 2 ? QColor( 200, 200, 200 ) : QColor( 240, 240, 240 ) );
		}
	}
	painter.drawImage( 0, 0, cut );
	painter.end();
	pPicture->setPixmap( shown );
	return pBox;
}

//-----------------------------------------------------------------------------
// Purpose: A card's right-click: copy and paste, add, rename, delete.
//-----------------------------------------------------------------------------
void CDetailEditor::ShowCardMenu( const NodePath_t &path, const QPoint &globalAt )
{
	const auto *pNode = Node( m_pDocument->GetDocument(), path );
	if ( !pNode )
	{
		return;
	}
	const QString szName = QString::fromStdString( pNode->GetKey() );
	QMenu menu( this );
	menu.addAction( tr( "Copy \"%1\"" ).arg( szName ), this, [ this, path ] {
			if ( const auto *pCopied = Node( m_pDocument->GetDocument(), path ) )
			{
				CopyNodes( { *pCopied } );
			}
		} )
		->setShortcut( QKeySequence::Copy );
	auto *pPaste = menu.addAction( tr( "Paste" ), this, [ this, path ] { InsertNodes( PastedNodes(), path, true ); } );
	pPaste->setShortcut( QKeySequence::Paste );
	pPaste->setEnabled( CanPasteNodes() );
	if ( path.size() >= 2 )
	{
		menu.addAction( tr( "Duplicate" ), this, [ this, path ] { DuplicateNode( path ); } )->setShortcut( QKeySequence( Qt::CTRL | Qt::Key_D ) );
	}
	menu.addSeparator();
	QMenu *pAdd = menu.addMenu( tr( "Add" ) );
	if ( path.size() == 2 )
	{
		pAdd->addAction( tr( "Type" ), this, &CDetailEditor::AddType );
		pAdd->addAction( tr( "Group" ), this, [ this, path ] { AddBlock( path, false ); } );
	}
	if ( path.size() == 3 )
	{
		pAdd->addAction( tr( "Sprite" ), this, [ this, path ] { AddBlock( path, false ); } );
		pAdd->addAction( tr( "Model" ), this, [ this, path ] { AddBlock( path, true ); } );
	}
	std::vector<PickerItem_t> fields;
	for ( const auto &key : m_Schema.GetKeys() )
	{
		if ( key.m_nDepth != static_cast<int>( path.size() ) || pNode->Find( key.m_szKey ) )
		{
			continue;
		}
		fields.push_back( { QString::fromStdString( CInterfaceMode::Instance().IsSimple() ? key.m_szLabel : key.m_szKey ), QString::fromStdString( key.m_szUnits ),
			[ this, path, key ] { SetField( path, QString::fromStdString( key.m_szKey ), QString::fromStdString( key.m_szDefault ) ); } } );
	}
	AddPicker( pAdd, tr( "Field" ), std::move( fields ), tr( "Every field is set" ) );
	menu.addSeparator();
	menu.addAction( tr( "Rename…" ), this, [ this, path ] { RenameNode( path ); } );
	menu.addSeparator();
	menu.addAction( tr( "Delete \"%1\"" ).arg( szName ), this, [ this, path ] { RemoveNode( path ); } );
	menu.exec( globalAt );
}
//-----------------------------------------------------------------------------
// Purpose: A field's right-click: copy it (or all of its block's), paste, set it on the blocks
//          beside, remove it.
//-----------------------------------------------------------------------------
void CDetailEditor::ShowFieldMenu( const NodePath_t &field, const QPoint &globalAt )
{
	const auto &document = m_pDocument->GetDocument();
	const auto *pField = Node( document, field );
	if ( !pField || !pField->IsPair() )
	{
		return;
	}
	const NodePath_t block( field.begin(), field.end() - 1 );
	const QString szKey = QString::fromStdString( pField->GetKey() );
	QMenu menu( this );
	menu.addAction( tr( "Copy \"%1\"" ).arg( szKey ), this, [ this, field ] { CopyField( field ); } );
	menu.addAction( tr( "Copy All Fields" ), this, [ this, field ] { CopyField( field, true ); } );
	auto *pPaste = menu.addAction( tr( "Paste" ), this, [ this, block ] { InsertNodes( PastedNodes(), block, true ); } );
	pPaste->setEnabled( CanPasteNodes() );
	menu.addSeparator();
	// Where it can go: entries beside it and in the whole type; groups or types beside it.
	const auto spread = [ & ]( const QString &szText, bool bWholeType ) {
		const auto nCount = SpreadTargets( document, block, bWholeType ).size();
		menu.addAction( szText.arg( nCount ), this, [ this, field, bWholeType ] { SpreadField( field, bWholeType ); } )->setEnabled( nCount > 0 );
	};
	const auto name = [ & ]( std::size_t nDepth ) { return QString::fromStdString( Node( document, NodePath_t( block.begin(), block.begin() + static_cast<std::ptrdiff_t>( nDepth ) ) )->GetKey() ); };
	if ( block.size() == 4 )
	{
		spread( tr( "Set on Other Entries in \"%2\" (%1)" ).arg( QStringLiteral( "%1" ), name( 3 ) ), false );
		spread( tr( "Set on Every Entry in \"%2\" (%1)" ).arg( QStringLiteral( "%1" ), name( 2 ) ), true );
	}
	else if ( block.size() == 3 )
	{
		spread( tr( "Set on Other Groups in \"%2\" (%1)" ).arg( QStringLiteral( "%1" ), name( 2 ) ), false );
	}
	else
	{
		spread( tr( "Set on Other Types (%1)" ), false );
	}
	menu.addSeparator();
	menu.addAction( tr( "Remove \"%1\"" ).arg( szKey ), this, [ this, field ] { RemoveNode( field ); } );
	menu.exec( globalAt );
}
//-----------------------------------------------------------------------------
// Purpose: The type list's right-click: a type's own menu, or adding and pasting types.
//-----------------------------------------------------------------------------
void CDetailEditor::ShowTypesMenu( const QPoint &at )
{
	if ( QListWidgetItem *pItem = m_pTypes->itemAt( at ) )
	{
		ShowCardMenu( DataPath( pItem->data( Qt::UserRole ) ), m_pTypes->viewport()->mapToGlobal( at ) );
		return;
	}
	QMenu menu( this );
	menu.addAction( tr( "Add Type" ), this, &CDetailEditor::AddType );
	const auto types = Types( m_pDocument->GetDocument() );
	auto *pPaste = menu.addAction( tr( "Paste" ), this, [ this, types ] {
		if ( !types.empty() )
		{
			InsertNodes( PastedNodes(), types.back().m_Path, true );
		}
	} );
	pPaste->setEnabled( CanPasteNodes() && !types.empty() );
	menu.exec( m_pTypes->viewport()->mapToGlobal( at ) );
}
