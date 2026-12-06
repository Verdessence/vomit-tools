//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: See MapFaceEdit.h.
//
//===========================================================================//
#include "MapFaceEdit.h"

#include <cmath>
#include <cstdint>
#include <optional>

#include <QButtonGroup>
#include <QCheckBox>
#include <QSettings>
#include <QPainter>
#include <QPixmap>
#include "MaterialPictures.h"
#include <QMouseEvent>
#include <QScrollArea>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

#include "map/MapEditor.h"

namespace
{

//-----------------------------------------------------------------------------
// Purpose: A spin box that shows nothing until a value is put in it, for faces that differ.
//-----------------------------------------------------------------------------
QDoubleSpinBox *MakeSpin( const QString &szName, double flMin, double flMax, double flStep, int nDecimals )
{
	auto *pSpin = new QDoubleSpinBox;
	pSpin->setObjectName( szName );
	pSpin->setRange( flMin, flMax );
	pSpin->setSingleStep( flStep );
	pSpin->setDecimals( nDecimals );
	pSpin->setKeyboardTracking( false );
	pSpin->setSpecialValueText( QStringLiteral( " " ) );
	return pSpin;
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose: Restore the Carve profile and expose the graph's signed coordinate system.
//-----------------------------------------------------------------------------
CMapSculptProfile::CMapSculptProfile( QWidget *pParent )
	: QWidget( pParent )
{
	setObjectName( QStringLiteral( "mapDispSculptProfile" ) );
	setMinimumSize( 240, 100 );
	setToolTip( tr( "Drag the graph to shape Carve's cross-section; the centre line is zero, above raises and below lowers" ) );
	const QVariantList values = QSettings{}.value( QStringLiteral( "maps/displacement/sculptProfile" ) ).toList();
	for ( int i = 0; i < values.size() && i < 9; ++i )
	{
		m_Profile[ i ] = std::clamp( values[ i ].toDouble(), -1.0, 1.0 );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Draw the cross-section against its zero line and brush limits.
//-----------------------------------------------------------------------------
void CMapSculptProfile::paintEvent( QPaintEvent * )
{
	QPainter painter( this );
	painter.fillRect( rect(), palette().base() );
	const QRectF area = QRectF( rect() ).adjusted( 8, 8, -8, -8 );
	painter.setPen( palette().mid().color() );
	painter.drawRect( area );
	painter.drawLine( QPointF( area.left(), area.center().y() ), QPointF( area.right(), area.center().y() ) );
	painter.drawLine( QPointF( area.center().x(), area.top() ), QPointF( area.center().x(), area.bottom() ) );
	QPolygonF line;
	for ( std::size_t i = 0; i < m_Profile.size(); ++i )
	{
		line << QPointF( area.left() + area.width() * i / 8.0, area.center().y() - area.height() * 0.5 * m_Profile[ i ] );
	}
	painter.setRenderHint( QPainter::Antialiasing );
	painter.setPen( QPen( palette().highlight().color(), 2 ) );
	painter.drawPolyline( line );
	painter.setBrush( palette().highlight() );
	for ( const QPointF &at : line )
	{
		painter.drawEllipse( at, 3, 3 );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Move the nearest profile handle and keep it for the next sculpt session.
//-----------------------------------------------------------------------------
void CMapSculptProfile::Drag( QPointF at )
{
	const QRectF area = QRectF( rect() ).adjusted( 8, 8, -8, -8 );
	const int n = std::clamp( static_cast<int>( std::lround( ( at.x() - area.left() ) / area.width() * 8 ) ), 0, 8 );
	m_Profile[ n ] = std::clamp( ( area.center().y() - at.y() ) / ( area.height() * 0.5 ), -1.0, 1.0 );
	QVariantList values;
	for ( const double fl : m_Profile )
	{
		values.push_back( fl );
	}
	QSettings{}.setValue( QStringLiteral( "maps/displacement/sculptProfile" ), values );
	update();
	emit Changed();
}

//-----------------------------------------------------------------------------
// Purpose: Start shaping a cross-section with the left button.
//-----------------------------------------------------------------------------
void CMapSculptProfile::mousePressEvent( QMouseEvent *pEvent )
{
	if ( pEvent->button() == Qt::LeftButton )
	{
		Drag( pEvent->position() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Continue shaping while the left button is held.
//-----------------------------------------------------------------------------
void CMapSculptProfile::mouseMoveEvent( QMouseEvent *pEvent )
{
	if ( pEvent->buttons() & Qt::LeftButton )
	{
		Drag( pEvent->position() );
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapFaceEdit::CMapFaceEdit( CMapEditor &editor, QWidget *pParent )
	: QWidget( pParent ),
	  m_Editor( editor )
{
	setObjectName( QStringLiteral( "mapFaceEdit" ) );
	// Hammer's two tabs: the texture sheet and the Displacement tab.
	auto *pOuter = new QVBoxLayout( this );
	pOuter->setContentsMargins( 0, 0, 0, 0 );
	m_pTabs = new QTabWidget;
	m_pTabs->setObjectName( QStringLiteral( "mapFaceEditTabs" ) );
	auto *pTexturePage = new QWidget;
	auto *pDispPage = new QWidget;
	m_pTabs->addTab( pTexturePage, tr( "Materials" ) );
	auto *pDispScroll = new QScrollArea;
	pDispScroll->setWidgetResizable( true );
	pDispScroll->setFrameShape( QFrame::NoFrame );
	pDispScroll->setWidget( pDispPage );
	m_pTabs->addTab( pDispScroll, tr( "Displacement" ) );
	pOuter->addWidget( m_pTabs );
	BuildDisplacementTab( pDispPage );
	// Each tab as tall as it needs, not as the tallest: the Displacement tab's room (it
	// scrolls) only while it shows, so Materials leaves no gap under it.
	auto fitTab = [ this, pTexturePage, pDispScroll ]( int nTab ) {
		pDispScroll->setMinimumSize( nTab == 1 ? QSize( 320, 400 ) : QSize( 0, 0 ) );
		pDispScroll->setSizePolicy( QSizePolicy::Preferred, nTab == 1 ? QSizePolicy::Preferred : QSizePolicy::Ignored );
		pTexturePage->setSizePolicy( QSizePolicy::Preferred, nTab == 0 ? QSizePolicy::Preferred : QSizePolicy::Ignored );
		m_pTabs->updateGeometry();
	};
	connect( m_pTabs, &QTabWidget::currentChanged, this, [ this, fitTab ]( int nTab ) {
		fitTab( nTab );
		if ( nTab != 1 )
			SetDispPaintMode( DispPaintMode_t::DISP_PAINT_NONE );
		emit PaintModeChanged();
	} );
	fitTab( 0 );
	auto *pLayout = new QVBoxLayout( pTexturePage );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	auto *pGrid = new QGridLayout;
	// Hammer's fields: the minimum is the "differs" blank, below any value the file can hold.
	m_pScaleX = MakeSpin( QStringLiteral( "mapFaceScaleX" ), -10000, 10000, 0.05, 4 );
	m_pScaleY = MakeSpin( QStringLiteral( "mapFaceScaleY" ), -10000, 10000, 0.05, 4 );
	m_pShiftX = MakeSpin( QStringLiteral( "mapFaceShiftX" ), -100000, 100000, 1, 2 );
	m_pShiftY = MakeSpin( QStringLiteral( "mapFaceShiftY" ), -100000, 100000, 1, 2 );
	m_pRotation = MakeSpin( QStringLiteral( "mapFaceRotation" ), -361, 360, 15, 2 );
	m_pLightmap = new QSpinBox;
	m_pLightmap->setObjectName( QStringLiteral( "mapFaceLightmap" ) );
	m_pLightmap->setRange( 0, 4096 );
	m_pLightmap->setKeyboardTracking( false );
	m_pLightmap->setSpecialValueText( QStringLiteral( " " ) );
	// As Hammer's sheet has them: scale and shift side by side, X above Y; Hammer++'s flip
	// buttons beside the shift, rotation and lightmap scale under them.
	pGrid->addWidget( new QLabel( tr( "Scale" ) ), 0, 1, Qt::AlignHCenter );
	pGrid->addWidget( new QLabel( tr( "Shift" ) ), 0, 2, Qt::AlignHCenter );
	pGrid->addWidget( new QLabel( tr( "X" ) ), 1, 0 );
	pGrid->addWidget( m_pScaleX, 1, 1 );
	pGrid->addWidget( m_pShiftX, 1, 2 );
	pGrid->addWidget( new QLabel( tr( "Y" ) ), 2, 0 );
	pGrid->addWidget( m_pScaleY, 2, 1 );
	pGrid->addWidget( m_pShiftY, 2, 2 );
	for ( const bool bU : { true, false } )
	{
		auto *pFlip = new QPushButton( bU ? tr( "X" ) : tr( "Y" ) );
		pFlip->setObjectName( bU ? QStringLiteral( "mapFaceFlipX" ) : QStringLiteral( "mapFaceFlipY" ) );
		pFlip->setToolTip( bU ? tr( "Flip the texture across its X axis (its X scale turned negative)" ) : tr( "Flip the texture across its Y axis (its Y scale turned negative)" ) );
		pFlip->setMaximumWidth( 28 );
		connect( pFlip, &QPushButton::clicked, this, [ this, bU ] {
			FieldChanged( tr( "Flip Texture" ), [ bU ]( vt::map::Side_t &side ) {
				vt::map::TextureAxis_t &axis = bU ? side.m_UAxis : side.m_VAxis;
				axis.m_flScale = -axis.m_flScale;
			} );
		} );
		pGrid->addWidget( pFlip, bU ? 1 : 2, 3 );
	}
	pGrid->addWidget( new QLabel( tr( "Rotation" ) ), 3, 0 );
	pGrid->addWidget( m_pRotation, 3, 1 );
	auto *pLightmapRow = new QHBoxLayout;
	auto *pLightmapLabel = new QLabel( tr( "Lightmap" ) );
	pLightmapLabel->setToolTip( tr( "Luxel scale: units to a lightmap pixel (smaller is sharper)" ) );
	pLightmapRow->addWidget( pLightmapLabel );
	pLightmapRow->addWidget( m_pLightmap, 1 );
	pGrid->addLayout( pLightmapRow, 3, 2, 1, 2 );
	pGrid->setColumnStretch( 1, 1 );
	pGrid->setColumnStretch( 2, 1 );
	pLayout->addLayout( pGrid );

	// Hammer++'s UV vectors: each texture axis's direction in the world, typed in.
	auto *pAxes = new QGridLayout;
	pAxes->addWidget( new QLabel( tr( "UV axes (X Y Z)" ) ), 0, 0, 1, 4 );
	for ( int nAxis = 0; nAxis < 2; nAxis++ )
	{
		pAxes->addWidget( new QLabel( nAxis == 0 ? tr( "U" ) : tr( "V" ) ), nAxis + 1, 0 );
		for ( int c = 0; c < 3; c++ )
		{
			auto *pEdit = new QLineEdit;
			pEdit->setObjectName( QStringLiteral( "mapFaceAxis%1%2" ).arg( nAxis == 0 ? QLatin1Char( 'U' ) : QLatin1Char( 'V' ) ).arg( QLatin1Char( "XYZ"[ c ] ) ) );
			pEdit->setValidator( new QDoubleValidator( pEdit ) );
			pEdit->setMinimumWidth( 40 );
			pEdit->setToolTip( tr( "Blank while the selected faces differ" ) );
			connect( pEdit, &QLineEdit::editingFinished, this, [ this, pEdit, nAxis, c ] {
				if ( m_bFilling || !pEdit->isModified() )
					return;
				pEdit->setModified( false );
				bool bNumber = false;
				const double flValue = pEdit->text().toDouble( &bNumber );
				if ( !bNumber )
					return;
				FieldChanged( tr( "Texture Axes" ), [ nAxis, c, flValue ]( vt::map::Side_t &side ) { ( nAxis == 0 ? side.m_UAxis : side.m_VAxis ).m_Axis[ static_cast<std::size_t>( c ) ] = flValue; } );
			} );
			m_AxisEdits[ static_cast<std::size_t>( nAxis * 3 + c ) ] = pEdit;
			pAxes->addWidget( pEdit, nAxis + 1, c + 1 );
		}
	}
	pLayout->addLayout( pAxes );

	// Justify laid out as Hammer++ has it, a cross (Fit and T over L C R over B), and Align
	// boxed beside it.
	auto *pBoxes = new QHBoxLayout;
	auto *pJustifyBox = new QGroupBox( tr( "Justify" ) );
	auto *pJustify = new QGridLayout( pJustifyBox );
	pJustify->setSpacing( 2 );
	const struct
	{
		const char *m_pszName;
		QString m_szText;
		vt::map::Justify_t m_nHow;
		int m_nRow;
		int m_nColumn;
		QString m_szTip;
	} buttons[] = {
		{ "mapFaceJustifyFit", tr( "Fit" ), vt::map::Justify_t::JUSTIFY_FIT, 0, 0, tr( "Fit the texture to the face once" ) },
		{ "mapFaceJustifyT", tr( "T" ), vt::map::Justify_t::JUSTIFY_TOP, 0, 1, tr( "Top" ) },
		{ "mapFaceJustifyL", tr( "L" ), vt::map::Justify_t::JUSTIFY_LEFT, 1, 0, tr( "Left" ) },
		{ "mapFaceJustifyC", tr( "C" ), vt::map::Justify_t::JUSTIFY_CENTER, 1, 1, tr( "Centre" ) },
		{ "mapFaceJustifyR", tr( "R" ), vt::map::Justify_t::JUSTIFY_RIGHT, 1, 2, tr( "Right" ) },
		{ "mapFaceJustifyB", tr( "B" ), vt::map::Justify_t::JUSTIFY_BOTTOM, 2, 1, tr( "Bottom" ) },
	};
	for ( const auto &button : buttons )
	{
		auto *pButton = new QPushButton( button.m_szText );
		pButton->setObjectName( QString::fromLatin1( button.m_pszName ) );
		pButton->setToolTip( button.m_szTip );
		pButton->setMaximumWidth( 36 );
		connect( pButton, &QPushButton::clicked, this, [ this, nHow = button.m_nHow ] { Justify( nHow ); } );
		pJustify->addWidget( pButton, button.m_nRow, button.m_nColumn );
	}
	m_pTreatAsOne = new QCheckBox( tr( "Treat as one" ) );
	m_pTreatAsOne->setObjectName( QStringLiteral( "mapFaceTreatAsOne" ) );
	m_pTreatAsOne->setToolTip( tr( "Justify and fit across all the selected faces together" ) );
	pJustify->addWidget( m_pTreatAsOne, 3, 0, 1, 3 );
	pBoxes->addWidget( pJustifyBox );
	auto *pAlignBox = new QGroupBox( tr( "Align" ) );
	auto *pAlign = new QVBoxLayout( pAlignBox );
	m_pAlignWorld = new QRadioButton( tr( "World" ) );
	m_pAlignWorld->setObjectName( QStringLiteral( "mapFaceAlignWorld" ) );
	m_pAlignWorld->setToolTip( tr( "The texture's axes along the world's, as Hammer projects it" ) );
	m_pAlignFace = new QRadioButton( tr( "Face" ) );
	m_pAlignFace->setObjectName( QStringLiteral( "mapFaceAlignFace" ) );
	m_pAlignFace->setToolTip( tr( "The texture's axes in the face's plane" ) );
	m_pAlignWorld->setAutoExclusive( false );
	m_pAlignFace->setAutoExclusive( false );
	pAlign->addWidget( m_pAlignWorld );
	pAlign->addWidget( m_pAlignFace );
	pAlign->addStretch( 1 );
	pBoxes->addWidget( pAlignBox, 1 );
	pLayout->addLayout( pBoxes );

	// Hammer++'s buttons under them: smoothing groups, marking the faces that wear the current
	// texture, and nodraw onto the selection.
	auto *pActions = new QHBoxLayout;
	auto *pSmoothing = new QPushButton( tr( "Smoothing…" ) );
	pSmoothing->setObjectName( QStringLiteral( "mapFaceSmoothingGroups" ) );
	pSmoothing->setToolTip( tr( "The selected faces' smoothing groups" ) );
	connect( pSmoothing, &QPushButton::clicked, this, &CMapFaceEdit::ShowSmoothingGroups );
	auto *pMark = new QPushButton( tr( "Mark" ) );
	pMark->setObjectName( QStringLiteral( "mapFaceMark" ) );
	pMark->setToolTip( tr( "Select every shown face that wears the current texture" ) );
	connect( pMark, &QPushButton::clicked, this, [ this ] { m_Editor.MarkCurrentTexture(); } );
	auto *pNodraw = new QPushButton( tr( "Apply Nodraw" ) );
	pNodraw->setObjectName( QStringLiteral( "mapFaceApplyNodraw" ) );
	pNodraw->setToolTip( tr( "Put tools/toolsnodraw on the selected faces" ) );
	connect( pNodraw, &QPushButton::clicked, this, [ this ] { m_Editor.ApplyMaterial( QStringLiteral( "TOOLS/TOOLSNODRAW" ), false ); } );
	pActions->addWidget( pSmoothing );
	pActions->addWidget( pMark );
	pActions->addWidget( pNodraw );
	pLayout->addLayout( pActions );

	auto *pTexture = new QHBoxLayout;
	auto *pTextureLabel = new QLabel( tr( "Texture" ) );
	pTexture->addWidget( pTextureLabel );
	m_pTexture = new QLineEdit;
	m_pTexture->setObjectName( QStringLiteral( "mapFaceTexture" ) );
	m_pTexture->setToolTip( tr( "The current texture: what Apply and a click in Apply mode put on faces" ) );
	pTexture->addWidget( m_pTexture, 1 );
	auto *pBrowse = new QPushButton( tr( "Browse…" ) );
	pBrowse->setObjectName( QStringLiteral( "mapFaceBrowse" ) );
	pTexture->addWidget( pBrowse );
	pLayout->addLayout( pTexture );
	// The Texture panel above holds the current texture and its Browse; the row is kept,
	// hidden, for the selection's name that it shows.
	for ( QWidget *pWidget : { static_cast<QWidget *>( m_pTexture ), static_cast<QWidget *>( pBrowse ) } )
		pWidget->hide();
	pTextureLabel->hide();
	m_pTexturePicture = new QLabel;
	m_pTexturePicture->setObjectName( QStringLiteral( "mapFaceTexturePicture" ) );
	m_pTexturePicture->setFixedSize( 64, 64 );
	m_pTexturePicture->setAlignment( Qt::AlignCenter );
	m_pTextureSize = new QLabel;
	m_pTextureSize->setObjectName( QStringLiteral( "mapFaceTextureSize" ) );
	auto *pPictureRow = new QHBoxLayout;
	pPictureRow->addWidget( m_pTexturePicture );
	pPictureRow->addWidget( m_pTextureSize );
	pPictureRow->addStretch();
	pLayout->addLayout( pPictureRow );
	// The Texture panel it sits in shows the picture already; the face's name below says what
	// the selection has. Kept, hidden, for what reads it.
	m_pTexturePicture->hide();
	m_pTextureSize->hide();
	m_pPictureLoader = new CMaterialPictureLoader( this );
	connect( m_pPictureLoader, &CMaterialPictureLoader::Ready, this, [ this ]( const QImage &image, QSize size ) {
		m_pTexturePicture->setPixmap( QPixmap::fromImage( image.scaled( 64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation ) ) );
		m_pTextureSize->setText( size.isValid() ? QStringLiteral( "%1×%2" ).arg( size.width() ).arg( size.height() ) : QString{} );
	} );
	connect( &m_Editor, &CMapEditor::CurrentMaterialChanged, this, &CMapFaceEdit::ShowMaterial );

	// Mode and Apply go in the Texture panel, beside the texture they put on faces
	// (GetModeRow); the editor places them.
	m_pModeRow = new QWidget;
	m_pModeRow->setObjectName( QStringLiteral( "mapFaceModeRow" ) );
	auto *pBottom = new QHBoxLayout( m_pModeRow );
	pBottom->setContentsMargins( 0, 0, 0, 0 );
	pBottom->addWidget( new QLabel( tr( "Mode" ) ) );
	m_pMode = new QComboBox;
	m_pMode->setObjectName( QStringLiteral( "mapFaceMode" ) );
	m_pMode->addItem( tr( "Lift+Select" ), static_cast<int>( FaceEditMode_t::FACE_EDIT_MODE_LIFT_SELECT ) );
	m_pMode->addItem( tr( "Lift" ), static_cast<int>( FaceEditMode_t::FACE_EDIT_MODE_LIFT ) );
	m_pMode->addItem( tr( "Select" ), static_cast<int>( FaceEditMode_t::FACE_EDIT_MODE_SELECT ) );
	m_pMode->addItem( tr( "Apply (texture only)" ), static_cast<int>( FaceEditMode_t::FACE_EDIT_MODE_APPLY ) );
	m_pMode->addItem( tr( "Apply (texture + values)" ), static_cast<int>( FaceEditMode_t::FACE_EDIT_MODE_APPLY_VALUES ) );
	// Its longest choice mustn't widen the side it sits in.
	m_pMode->setSizeAdjustPolicy( QComboBox::AdjustToMinimumContentsLengthWithIcon );
	m_pMode->setMinimumContentsLength( 6 );
	pBottom->addWidget( m_pMode, 1 );
	auto *pApply = new QPushButton( tr( "Apply" ) );
	pApply->setObjectName( QStringLiteral( "mapFaceApply" ) );
	pApply->setToolTip( tr( "The current texture and the sheet's values onto the selected faces" ) );
	pBottom->addWidget( pApply );
	pLayout->addStretch( 1 );

	auto spin = [ this ]( QDoubleSpinBox *pSpin, const QString &szName, auto pfnSet ) {
		connect( pSpin, &QDoubleSpinBox::valueChanged, this, [ this, pSpin, szName, pfnSet ]( double flValue ) {
			if ( !m_bFilling && flValue > pSpin->minimum() )
			{
				FieldChanged( szName, [ pfnSet, flValue ]( vt::map::Side_t &side ) { pfnSet( side, flValue ); } );
			}
		} );
	};
	spin( m_pScaleX, tr( "Texture Scale" ), []( vt::map::Side_t &side, double fl ) { side.m_UAxis.m_flScale = fl; } );
	spin( m_pScaleY, tr( "Texture Scale" ), []( vt::map::Side_t &side, double fl ) { side.m_VAxis.m_flScale = fl; } );
	spin( m_pShiftX, tr( "Texture Shift" ), []( vt::map::Side_t &side, double fl ) { side.m_UAxis.m_flShift = fl; } );
	spin( m_pShiftY, tr( "Texture Shift" ), []( vt::map::Side_t &side, double fl ) { side.m_VAxis.m_flShift = fl; } );
	connect( m_pRotation, &QDoubleSpinBox::valueChanged, this, [ this ]( double flValue ) {
		if ( !m_bFilling && flValue > m_pRotation->minimum() )
		{
			m_Editor.EditSelectedFaces( tr( "Texture Rotation" ), [ flValue ]( vt::map::Side_t &side, const vt::map::Point_t &normal, const std::vector<vt::map::Point_t> & ) { vt::map::SetRotation( side, normal, flValue ); } );
		}
	} );
	connect( m_pLightmap, &QSpinBox::valueChanged, this, [ this ]( int nValue ) {
		if ( !m_bFilling && nValue > 0 )
		{
			FieldChanged( tr( "Lightmap Scale" ), [ nValue ]( vt::map::Side_t &side ) { side.m_nLightmapScale = nValue; } );
		}
	} );
	connect( m_pAlignWorld, &QRadioButton::clicked, this, [ this ] { Align( true ); } );
	connect( m_pAlignFace, &QRadioButton::clicked, this, [ this ] { Align( false ); } );
	connect( m_pTexture, &QLineEdit::editingFinished, this, [ this ] {
		if ( m_pTexture->text().trimmed().isEmpty() )
			ShowMaterial( {} );
		else
			m_Editor.SetCurrentMaterial( m_pTexture->text() );
	} );
	connect( pBrowse, &QPushButton::clicked, this, [ this ] { m_Editor.BrowseMaterial(); } );
	// The sheet's values go with the texture only in the texture tool, where the sheet shows.
	connect( pApply, &QPushButton::clicked, this, [ this ] { m_Editor.ApplyCurrentTexture( m_Editor.GetTool() == MapTool_t::MAP_TOOL_TEXTURE ); } );
}

//-----------------------------------------------------------------------------
// Purpose: Edit memberships immediately, so each group click has its own undo step.
//-----------------------------------------------------------------------------
void CMapFaceEdit::ShowSmoothingGroups()
{
	if ( !m_pSmoothingGroups )
	{
		m_pSmoothingGroups = new QDialog( this );
		m_pSmoothingGroups->setObjectName( QStringLiteral( "mapSmoothingGroups" ) );
		m_pSmoothingGroups->setWindowTitle( tr( "Smoothing Groups" ) );
		auto *pLayout = new QVBoxLayout( m_pSmoothingGroups );
		auto *pHint = new QLabel( tr( "Assign the selected faces to groups. A mixed box means only some faces belong.\nSmoothing affects compiled brush lighting; displacements use their own smoothing." ) );
		pHint->setWordWrap( true );
		pLayout->addWidget( pHint );
		auto *pGrid = new QGridLayout;
		for ( int i = 0; i < 24; ++i )
		{
			auto *pGroup = new QCheckBox( QString::number( i + 1 ) );
			pGroup->setObjectName( QStringLiteral( "mapSmoothingGroup%1" ).arg( i + 1 ) );
			pGroup->setTristate();
			connect( pGroup, &QCheckBox::clicked, this, [ this, i ] { ToggleSmoothingGroup( i ); } );
			m_SmoothingGroups[ i ] = pGroup;
			pGrid->addWidget( pGroup, i / 8, i % 8 );
		}
		pLayout->addLayout( pGrid );
		auto *pClose = new QDialogButtonBox( QDialogButtonBox::Close );
		connect( pClose, &QDialogButtonBox::rejected, m_pSmoothingGroups, &QDialog::reject );
		pLayout->addWidget( pClose );
	}
	RefreshSmoothingGroups();
	m_pSmoothingGroups->show();
	m_pSmoothingGroups->raise();
	m_pSmoothingGroups->activateWindow();
}

//-----------------------------------------------------------------------------
// Purpose: Show shared and mixed memberships after selection changes, edits and undo.
//-----------------------------------------------------------------------------
void CMapFaceEdit::RefreshSmoothingGroups()
{
	if ( !m_pSmoothingGroups )
		return;
	const auto *pScene = m_Editor.GetDocument().GetScene();
	std::uint32_t nAll = ~std::uint32_t{ 0 }, nAny = 0;
	bool bHasFaces = false;
	for ( const auto &face : m_Editor.GetSelectedFaces() )
	{
		if ( !pScene || face.m_nSolid >= pScene->m_Map.m_Solids.size() || face.m_nSide >= pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides.size() )
			continue;
		const auto nGroups = pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ].m_nSmoothingGroups;
		nAll &= nGroups;
		nAny |= nGroups;
		bHasFaces = true;
	}
	for ( int i = 0; i < 24; ++i )
	{
		const auto nBit = std::uint32_t{ 1 } << i;
		m_SmoothingGroups[ i ]->setEnabled( bHasFaces );
		m_SmoothingGroups[ i ]->setCheckState( bHasFaces && ( nAll & nBit ) ? Qt::Checked : ( nAny & nBit ) ? Qt::PartiallyChecked
																											: Qt::Unchecked );
	}
}

//-----------------------------------------------------------------------------
// Purpose: A mixed or absent group joins every face; a shared group leaves every face.
//-----------------------------------------------------------------------------
void CMapFaceEdit::ToggleSmoothingGroup( int nGroup )
{
	const auto *pScene = m_Editor.GetDocument().GetScene();
	if ( !pScene )
		return;
	const auto nBit = std::uint32_t{ 1 } << nGroup;
	bool bAll = true;
	for ( const auto &face : m_Editor.GetSelectedFaces() )
	{
		if ( face.m_nSolid < pScene->m_Map.m_Solids.size() && face.m_nSide < pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides.size() )
			bAll &= ( pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ].m_nSmoothingGroups & nBit ) != 0;
	}
	FieldChanged( tr( "Smoothing Group %1" ).arg( nGroup + 1 ), [ nBit, bAll ]( vt::map::Side_t &side ) {
		if ( bAll )
			side.m_nSmoothingGroups &= ~nBit;
		else
			side.m_nSmoothingGroups |= nBit;
	} );
	RefreshSmoothingGroups();
}

//-----------------------------------------------------------------------------
// Purpose: Hammer's Displacement tab: the buttons that work on the selected faces at once,
//          the attributes, Noise's range, and the brush the 3D views paint with.
//-----------------------------------------------------------------------------
void CMapFaceEdit::BuildDisplacementTab( QWidget *pPage )
{
	auto *pLayout = new QVBoxLayout( pPage );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	auto button = [ & ]( QGridLayout *pGrid, int nRow, int nColumn, const QString &szText, const QString &szName, const QString &szTip ) {
		auto *pButton = new QPushButton( szText );
		pButton->setObjectName( szName );
		pButton->setToolTip( szTip );
		pGrid->addWidget( pButton, nRow, nColumn );
		return pButton;
	};
	// Hammer's buttons: Select, Paint Geometry and Paint Alpha say what a click in 3D does; the
	// rest work on the selected faces at once.
	auto *pButtons = new QGridLayout;
	m_pPaintModes = new QButtonGroup( this );
	const struct
	{
		DispPaintMode_t m_nMode;
		QString m_szText;
		QString m_szName;
		QString m_szTip;
		int m_nRow;
	} modes[] = {
		{ DispPaintMode_t::DISP_PAINT_NONE, tr( "Select" ), QStringLiteral( "mapDispSelect" ), tr( "A click picks faces (Ctrl adds, Shift takes the brush)" ), 0 },
		{ DispPaintMode_t::DISP_PAINT_GEOMETRY, tr( "Paint Geometry" ), QStringLiteral( "mapDispPaintGeometry" ), tr( "The left button raises the selected displacements under the brush, the right lowers; Alt+drag sizes the brush, Alt+right-click takes a face's normal as the axis" ), 1 },
		{ DispPaintMode_t::DISP_PAINT_SCULPT, tr( "Sculpt" ), QStringLiteral( "mapDispSculpt" ), tr( "Push or Carve the selected surfaces; right-drag sizes the brush, Ctrl reverses, Shift smooths" ), 3 },
		{ DispPaintMode_t::DISP_PAINT_ALPHA, tr( "Paint Alpha" ), QStringLiteral( "mapDispPaintAlpha" ), tr( "The left button paints in the second texture of a blended material, the right paints it out" ), 1 },
	};
	for ( const auto &mode : modes )
	{
		QPushButton *pButton = button( pButtons, mode.m_nRow, mode.m_nMode == DispPaintMode_t::DISP_PAINT_ALPHA ? 1 : 0, mode.m_szText, mode.m_szName, mode.m_szTip );
		if ( mode.m_nMode == DispPaintMode_t::DISP_PAINT_SCULPT )
		{
			pButtons->removeWidget( pButton );
			pButtons->addWidget( pButton, mode.m_nRow, 0, 1, 3 );
		}
		pButton->setCheckable( true );
		m_pPaintModes->addButton( pButton, static_cast<int>( mode.m_nMode ) );
	}
	m_pPaintModes->button( static_cast<int>( DispPaintMode_t::DISP_PAINT_NONE ) )->setChecked( true );
	connect( button( pButtons, 0, 1, tr( "Create" ), QStringLiteral( "mapDispCreate" ), tr( "A displacement at the power below on each selected four-sided face" ) ), &QPushButton::clicked, this, [ this ] { m_Editor.CreateDisplacements( GetDispPower() ); } );
	connect( button( pButtons, 0, 2, tr( "Destroy" ), QStringLiteral( "mapDispDestroy" ), tr( "The selected faces' displacements taken off: plain faces again" ) ), &QPushButton::clicked, this, [ this ] { m_Editor.DestroyDisplacements(); } );
	connect( button( pButtons, 1, 2, tr( "Invert Alpha" ), QStringLiteral( "mapDispInvertAlpha" ), tr( "The two textures of a blended material swapped over the selected displacements" ) ), &QPushButton::clicked, this, [ this ] { m_Editor.InvertDisplacementAlpha(); } );
	connect( button( pButtons, 2, 0, tr( "Subdivide" ), QStringLiteral( "mapDispSubdivide" ), tr( "Round the selected base surfaces together, preserving painted heights and alpha" ) ), &QPushButton::clicked, this, [ this ] { m_Editor.SubdivideDisplacements(); } );
	connect( button( pButtons, 2, 1, tr( "Noise" ), QStringLiteral( "mapDispNoise" ), tr( "Every point moved along its face's normal by a random amount between Min and Max" ) ), &QPushButton::clicked, this, [ this ] { m_Editor.NoiseDisplacements( m_pNoiseMin->value(), m_pNoiseMax->value() ); } );
	connect( button( pButtons, 2, 2, tr( "Sew" ), QStringLiteral( "mapDispSew" ), tr( "The selected displacements' edges put together where their faces meet (and onto plain faces among them)" ) ), &QPushButton::clicked, this, [ this ] { m_Editor.SewDisplacements(); } );
	pLayout->addLayout( pButtons );

	// The paint panel Hammer opens for Paint Geometry and Paint Alpha.
	auto *pPaintBox = new QGroupBox( tr( "Paint" ) );
	auto *pPaint = new QGridLayout( pPaintBox );
	m_pEffect = new QComboBox;
	m_pEffect->setObjectName( QStringLiteral( "mapDispEffect" ) );
	m_pEffect->addItem( tr( "Raise/Lower" ), static_cast<int>( vt::map::PaintEffect_t::PAINT_EFFECT_RAISE_LOWER ) );
	m_pEffect->addItem( tr( "Raise To" ), static_cast<int>( vt::map::PaintEffect_t::PAINT_EFFECT_RAISE_TO ) );
	m_pEffect->addItem( tr( "Smooth" ), static_cast<int>( vt::map::PaintEffect_t::PAINT_EFFECT_SMOOTH ) );
	m_pAxis = new QComboBox;
	m_pAxis->setObjectName( QStringLiteral( "mapDispAxis" ) );
	m_pAxis->addItem( tr( "Face Normal" ), -1 );
	m_pAxis->addItem( tr( "Subdiv Normal" ), -2 );
	m_pAxis->addItem( QStringLiteral( "X" ), 0 );
	m_pAxis->addItem( QStringLiteral( "Y" ), 1 );
	m_pAxis->addItem( QStringLiteral( "Z" ), 2 );
	m_pAxis->setToolTip( tr( "Face Normal: each displacement's own, or the face Alt+right-clicked in a 3D view" ) );
	// The panel is narrow: the boxes may shrink below their longest entry.
	for ( QComboBox *pBox : { m_pEffect, m_pAxis } )
	{
		pBox->setSizeAdjustPolicy( QComboBox::AdjustToMinimumContentsLengthWithIcon );
		pBox->setMinimumContentsLength( 8 );
	}
	m_pRadius = new QDoubleSpinBox;
	m_pRadius->setObjectName( QStringLiteral( "mapDispRadius" ) );
	m_pRadius->setRange( 1, 8192 );
	m_pRadius->setValue( 64.0 );
	m_pRadius->setToolTip( tr( "The painting sphere's radius, in units ([ and ], or Alt+drag, in a 3D view)" ) );
	m_pAmount = new QDoubleSpinBox;
	m_pAmount->setObjectName( QStringLiteral( "mapDispAmount" ) );
	m_pAmount->setRange( -10000, 10000 );
	m_pAmount->setValue( 8.0 );
	m_pAmount->setToolTip( tr( "Raise/Lower: how far a stroke moves points; Raise To: the height it puts them at, off the base face; Smooth: how much (0 to 1)" ) );
	m_pAlphaValue = new QDoubleSpinBox;
	m_pAlphaValue->setObjectName( QStringLiteral( "mapDispAlphaValue" ) );
	m_pAlphaValue->setRange( 0, 255 );
	m_pAlphaValue->setValue( 25.0 );
	m_pAlphaValue->setToolTip( tr( "Raise/Lower: how much alpha a stroke adds or takes; Raise To: the alpha it sets (0 to 255)" ) );
	m_pAmountLabel = new QLabel( tr( "Distance" ) );
	m_pSoftEdge = new QCheckBox( tr( "Soft edge" ) );
	m_pSoftEdge->setObjectName( QStringLiteral( "mapDispSoftEdge" ) );
	m_pSoftEdge->setChecked( true );
	m_pSoftEdge->setToolTip( tr( "Points near the sphere's centre move most, those near its edge least; off (Hard-Edge), all alike" ) );
	m_pAutosew = new QCheckBox( tr( "Autosew" ) );
	m_pAutosew->setObjectName( QStringLiteral( "mapDispAutosew" ) );
	m_pAutosew->setToolTip( tr( "Sew the painted displacements after every stroke" ) );
	pPaint->addWidget( new QLabel( tr( "Effect" ) ), 0, 0 );
	pPaint->addWidget( m_pEffect, 0, 1 );
	pPaint->addWidget( new QLabel( tr( "Axis" ) ), 0, 2 );
	pPaint->addWidget( m_pAxis, 0, 3 );
	pPaint->addWidget( new QLabel( tr( "Radius" ) ), 1, 0 );
	pPaint->addWidget( m_pRadius, 1, 1 );
	pPaint->addWidget( m_pAmountLabel, 1, 2 );
	pPaint->addWidget( m_pAmount, 1, 3 );
	pPaint->addWidget( m_pAlphaValue, 1, 3 );
	pPaint->addWidget( m_pSoftEdge, 2, 0, 1, 2 );
	pPaint->addWidget( m_pAutosew, 2, 2, 1, 2 );
	m_pSelectedOnly = new QCheckBox( tr( "Selected only" ) );
	m_pSelectedOnly->setObjectName( QStringLiteral( "mapDispSelectedOnly" ) );
	m_pSelectedOnly->setToolTip( tr( "Paint only selected displacements; off, paint every shown displacement inside the brush sphere" ) );
	m_pSelectedOnly->setChecked( QSettings{}.value( QStringLiteral( "maps/displacement/selectedOnly" ), true ).toBool() );
	connect( m_pSelectedOnly, &QCheckBox::toggled, this, []( bool bOn ) { QSettings{}.setValue( QStringLiteral( "maps/displacement/selectedOnly" ), bOn ); } );
	pPaint->addWidget( m_pSelectedOnly, 3, 0, 1, 4 );
	m_pSpatial = new QCheckBox( tr( "Spatial" ) );
	m_pSpatial->setObjectName( QStringLiteral( "mapDispSpatial" ) );
	m_pSpatial->setChecked( true );
	m_pVertexRadius = new QSpinBox;
	m_pVertexRadius->setObjectName( QStringLiteral( "mapDispVertexRadius" ) );
	m_pVertexRadius->setRange( 0, 8 );
	m_pVertexRadius->setValue( 1 );
	m_pVertexRadius->setToolTip( tr( "Fixed brush radius in grid steps; 0 affects the nearest vertex alone" ) );
	pPaint->addWidget( m_pSpatial, 4, 0 );
	pPaint->addWidget( new QLabel( tr( "Vertex radius" ) ), 4, 2 );
	pPaint->addWidget( m_pVertexRadius, 4, 3 );
	auto spatialChanged = [ this ] {
		m_pRadius->setEnabled( m_pSpatial->isChecked() );
		m_pSoftEdge->setEnabled( m_pSpatial->isChecked() );
		m_pVertexRadius->setEnabled( !m_pSpatial->isChecked() );
	};
	connect( m_pSpatial, &QCheckBox::toggled, this, spatialChanged );
	spatialChanged();
	m_pVertexRadius->setValue( QSettings{}.value( QStringLiteral( "maps/displacement/vertexRadius" ), 1 ).toInt() );
	connect( m_pVertexRadius, &QSpinBox::valueChanged, this, []( int n ) { QSettings{}.setValue( QStringLiteral( "maps/displacement/vertexRadius" ), n ); } );
	for ( QDoubleSpinBox *pBox : { m_pRadius, m_pAmount, m_pAlphaValue } )
	{
		const QString szKey = QStringLiteral( "maps/displacement/" ) + pBox->objectName();
		pBox->setValue( QSettings{}.value( szKey, pBox->value() ).toDouble() );
		connect( pBox, &QDoubleSpinBox::valueChanged, this, [ szKey ]( double flValue ) { QSettings{}.setValue( szKey, flValue ); } );
	}
	for ( QComboBox *pBox : { m_pEffect, m_pAxis } )
	{
		const QString szKey = QStringLiteral( "maps/displacement/" ) + pBox->objectName();
		pBox->setCurrentIndex( std::clamp( QSettings{}.value( szKey, pBox->currentIndex() ).toInt(), 0, pBox->count() - 1 ) );
		connect( pBox, &QComboBox::currentIndexChanged, this, [ szKey ]( int nValue ) { QSettings{}.setValue( szKey, nValue ); } );
	}
	for ( QCheckBox *pBox : { m_pSoftEdge, m_pAutosew, m_pSpatial } )
	{
		const QString szKey = QStringLiteral( "maps/displacement/" ) + pBox->objectName();
		pBox->setChecked( QSettings{}.value( szKey, pBox->isChecked() ).toBool() );
		connect( pBox, &QCheckBox::toggled, this, [ szKey ]( bool bOn ) { QSettings{}.setValue( szKey, bOn ); } );
	}
	pLayout->addWidget( pPaintBox );
	auto *pSculptBox = new QGroupBox( tr( "Sculpt" ) );
	pSculptBox->setObjectName( QStringLiteral( "mapDispSculptPanel" ) );
	auto *pSculpt = new QFormLayout( pSculptBox );
	auto choice = [ this, pSculpt ]( const QString &szLabel, const QString &szName, const QStringList &items ) {
		auto *pBox = new QComboBox;
		pBox->setObjectName( szName );
		pBox->addItems( items );
		const QString szKey = QStringLiteral( "maps/displacement/" ) + szName;
		pBox->setCurrentIndex( std::clamp( QSettings{}.value( szKey, 0 ).toInt(), 0, pBox->count() - 1 ) );
		connect( pBox, &QComboBox::currentIndexChanged, this, [ szKey ]( int n ) { QSettings{}.setValue( szKey, n ); } );
		pSculpt->addRow( szLabel, pBox );
		return pBox;
	};
	auto number = [ this, pSculpt ]( const QString &szLabel, const QString &szName, double flMin, double flMax, double flDefault ) {
		auto *pBox = new QDoubleSpinBox;
		pBox->setObjectName( szName );
		pBox->setRange( flMin, flMax );
		pBox->setDecimals( 2 );
		const QString szKey = QStringLiteral( "maps/displacement/" ) + szName;
		pBox->setValue( QSettings{}.value( szKey, flDefault ).toDouble() );
		connect( pBox, &QDoubleSpinBox::valueChanged, this, [ szKey ]( double fl ) { QSettings{}.setValue( szKey, fl ); } );
		pSculpt->addRow( szLabel, pBox );
		return pBox;
	};
	m_pSculptKind = choice( tr( "Tool" ), QStringLiteral( "mapDispSculptKind" ), { tr( "Push" ), tr( "Carve" ) } );
	m_pSculptOffset = choice( tr( "Offset mode" ), QStringLiteral( "mapDispSculptOffset" ), { tr( "Absolute" ), tr( "Adaptive" ) } );
	m_pSculptDistance = number( tr( "Offset distance" ), QStringLiteral( "mapDispSculptDistance" ), 0, 10000, 8 );
	m_pSculptPercent = number( tr( "Offset percent" ), QStringLiteral( "mapDispSculptPercent" ), 0, 100, 10 );
	m_pSculptSmoothing = number( tr( "Smoothing" ), QStringLiteral( "mapDispSculptSmoothing" ), 0, 100, 0 );
	m_pSculptBounds = choice( tr( "Bounds limit" ), QStringLiteral( "mapDispSculptBounds" ), { tr( "Attenuated" ), tr( "Additive" ) } );
	m_pSculptDirection = choice( tr( "Normal direction" ), QStringLiteral( "mapDispSculptDirection" ), { QStringLiteral( "X" ), QStringLiteral( "Y" ), QStringLiteral( "Z" ), tr( "Brush Center" ), tr( "Screen" ), tr( "Selected" ) } );
	if ( !QSettings{}.contains( QStringLiteral( "maps/displacement/mapDispSculptDirection" ) ) )
	{
		m_pSculptDirection->setCurrentIndex( 2 );
	}
	m_pFalloffPosition = number( tr( "Full offset to (%)" ), QStringLiteral( "mapDispSculptFalloffPosition" ), 0, 100, 50 );
	m_pFalloffFinal = number( tr( "Offset at edge (%)" ), QStringLiteral( "mapDispSculptFalloffFinal" ), 0, 100, 0 );
	m_pProfile = new CMapSculptProfile;
	pSculpt->addRow( m_pProfile );
	pLayout->addWidget( pSculptBox );
	auto sculptChanged = [ this ] {
		m_pProfile->setVisible( m_pSculptKind->currentIndex() == 1 );
		m_pSculptDistance->setEnabled( m_pSculptOffset->currentIndex() == 0 );
		m_pSculptPercent->setEnabled( m_pSculptOffset->currentIndex() == 1 );
	};
	connect( m_pSculptKind, &QComboBox::currentIndexChanged, this, sculptChanged );
	connect( m_pSculptOffset, &QComboBox::currentIndexChanged, this, sculptChanged );
	sculptChanged();
	auto showPaint = [ this, pPaintBox, pPaint, pSculptBox, spatialChanged ] {
		const DispPaintMode_t nMode = GetDispPaintMode();
		pPaintBox->setEnabled( nMode != DispPaintMode_t::DISP_PAINT_NONE );
		const bool bSculpt = nMode == DispPaintMode_t::DISP_PAINT_SCULPT;
		pSculptBox->setVisible( bSculpt );
		for ( const auto &[ r, c ] : std::array<std::pair<int, int>, 7>{ { { 0, 0 }, { 0, 1 }, { 0, 2 }, { 0, 3 }, { 4, 0 }, { 4, 2 }, { 4, 3 } } } )
		{
			if ( QLayoutItem *pItem = pPaint->itemAtPosition( r, c ); pItem && pItem->widget() )
			{
				pItem->widget()->setVisible( !bSculpt );
			}
		}
		m_pSoftEdge->setVisible( !bSculpt );
		m_pAmountLabel->setVisible( !bSculpt );
		m_pEffect->setEnabled( !bSculpt );
		m_pAmount->setEnabled( !bSculpt );
		m_pSpatial->setEnabled( !bSculpt );
		if ( bSculpt )
		{
			m_pRadius->setEnabled( true );
			m_pSoftEdge->setEnabled( false );
			m_pVertexRadius->setEnabled( false );
		}
		else
		{
			spatialChanged();
		}
		const bool bAlpha = nMode == DispPaintMode_t::DISP_PAINT_ALPHA;
		m_pAmount->setVisible( !bAlpha && !bSculpt );
		m_pAlphaValue->setVisible( bAlpha );
		m_pAmountLabel->setText( bAlpha ? tr( "Value" ) : tr( "Distance" ) );
		m_pAxis->setEnabled( !bAlpha );
		m_pAutosew->setEnabled( !bAlpha );
		emit PaintModeChanged();
	};
	connect( m_pPaintModes, &QButtonGroup::idToggled, this, [ showPaint ]( int, bool bOn ) {
		if ( bOn )
		{
			showPaint();
		}
	} );
	showPaint();

	auto *pNoise = new QHBoxLayout;
	m_pNoiseMin = new QDoubleSpinBox;
	m_pNoiseMin->setObjectName( QStringLiteral( "mapDispNoiseMin" ) );
	m_pNoiseMin->setRange( -10000, 10000 );
	m_pNoiseMin->setValue( -4.0 );
	m_pNoiseMax = new QDoubleSpinBox;
	m_pNoiseMax->setObjectName( QStringLiteral( "mapDispNoiseMax" ) );
	m_pNoiseMax->setRange( -10000, 10000 );
	m_pNoiseMax->setValue( 4.0 );
	pNoise->addWidget( new QLabel( tr( "Noise min" ) ) );
	pNoise->addWidget( m_pNoiseMin, 1 );
	pNoise->addWidget( new QLabel( tr( "max" ) ) );
	pNoise->addWidget( m_pNoiseMax, 1 );
	pLayout->addLayout( pNoise );

	// Attributes, applied together.
	auto *pAttributesBox = new QGroupBox( tr( "Attributes" ) );
	auto *pAttributes = new QGridLayout( pAttributesBox );
	m_pPower = new QSpinBox;
	m_pPower->setObjectName( QStringLiteral( "mapDispPower" ) );
	m_pPower->setRange( 2, 4 );
	m_pPower->setValue( 3 );
	m_pPower->setToolTip( tr( "2: a 5 by 5 grid, 3: 9 by 9, 4: 17 by 17 (heavy, and prone to physics trouble)" ) );
	m_pElevation = new QDoubleSpinBox;
	m_pElevation->setObjectName( QStringLiteral( "mapDispElevation" ) );
	m_pElevation->setRange( -100000, 100000 );
	m_pElevation->setDecimals( 2 );
	m_pElevation->setToolTip( tr( "How far the whole surface stands off its face, along the normal" ) );
	m_pScale = new QDoubleSpinBox;
	m_pScale->setObjectName( QStringLiteral( "mapDispScale" ) );
	m_pScale->setRange( -100, 100 );
	m_pScale->setDecimals( 3 );
	m_pScale->setValue( 1.0 );
	m_pScale->setToolTip( tr( "The surface's height off its face times this, once, on Apply" ) );
	m_pNoPhysics = new QCheckBox( tr( "No Physics Collision" ) );
	m_pNoPhysics->setObjectName( QStringLiteral( "mapDispNoPhysics" ) );
	m_pNoHull = new QCheckBox( tr( "No Hull Collision" ) );
	m_pNoHull->setObjectName( QStringLiteral( "mapDispNoHull" ) );
	m_pNoRay = new QCheckBox( tr( "No Ray Collision" ) );
	m_pNoRay->setObjectName( QStringLiteral( "mapDispNoRay" ) );
	auto *pApply = new QPushButton( tr( "Apply" ) );
	pApply->setObjectName( QStringLiteral( "mapDispApply" ) );
	pApply->setToolTip( tr( "The power, elevation, scale and collision onto the selected displacements (another power resamples the surface)" ) );
	connect( pApply, &QPushButton::clicked, this, [ this ] {
		const int nFlags = ( m_pNoPhysics->isChecked() ? vt::map::DISP_FLAG_NO_PHYSICS : 0 ) | ( m_pNoHull->isChecked() ? vt::map::DISP_FLAG_NO_HULL : 0 ) | ( m_pNoRay->isChecked() ? vt::map::DISP_FLAG_NO_RAY : 0 );
		m_Editor.SetDisplacementAttributes( GetDispPower(), m_pElevation->value(), m_pScale->value(), nFlags );
		m_pScale->setValue( 1.0 );
	} );
	pAttributes->addWidget( new QLabel( tr( "Power" ) ), 0, 0 );
	pAttributes->addWidget( m_pPower, 0, 1 );
	pAttributes->addWidget( new QLabel( tr( "Elev" ) ), 0, 2 );
	pAttributes->addWidget( m_pElevation, 0, 3 );
	pAttributes->addWidget( new QLabel( tr( "Scale" ) ), 1, 0 );
	pAttributes->addWidget( m_pScale, 1, 1 );
	pAttributes->addWidget( pApply, 1, 3 );
	pAttributes->addWidget( m_pNoPhysics, 2, 0, 1, 4 );
	pAttributes->addWidget( m_pNoHull, 3, 0, 1, 4 );
	pAttributes->addWidget( m_pNoRay, 4, 0, 1, 4 );
	pLayout->addWidget( pAttributesBox );

	// Masks: how selected displacements show in the 3D views.
	auto *pMasks = new QHBoxLayout;
	m_pGridMask = new QCheckBox( tr( "Grid" ) );
	m_pGridMask->setObjectName( QStringLiteral( "mapDispMaskGrid" ) );
	m_pGridMask->setToolTip( tr( "Hide the selected displacements' wireframe grid" ) );
	m_pSelectMask = new QCheckBox( tr( "Select" ) );
	m_pSelectMask->setObjectName( QStringLiteral( "mapDispMaskSelect" ) );
	m_pSelectMask->setToolTip( tr( "Hide the red shading of the selected displacements" ) );
	pMasks->addWidget( new QLabel( tr( "Masks" ) ) );
	pMasks->addWidget( m_pGridMask );
	pMasks->addWidget( m_pSelectMask );
	pMasks->addStretch( 1 );
	pLayout->addLayout( pMasks );
	m_pCollapsible = new QCheckBox( tr( "Show collapsible vertices" ) );
	m_pCollapsible->setObjectName( QStringLiteral( "mapDispCollapsible" ) );
	m_pCollapsible->setToolTip( tr( "Pink markers show disabled vertices and fine seam vertices the compiler interpolates to meet a coarser neighbour" ) );
	pLayout->addWidget( m_pCollapsible );
	connect( m_pCollapsible, &QCheckBox::toggled, this, &CMapFaceEdit::PaintModeChanged );
	for ( QCheckBox *pBox : { m_pGridMask, m_pSelectMask } )
	{
		connect( pBox, &QCheckBox::toggled, this, &CMapFaceEdit::PaintModeChanged );
	}
	pLayout->addStretch( 1 );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
DispPaintMode_t CMapFaceEdit::GetDispPaintMode() const
{
	return static_cast<DispPaintMode_t>( std::max( 0, m_pPaintModes->checkedId() ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapFaceEdit::SetDispPaintMode( DispPaintMode_t nMode )
{
	m_pPaintModes->button( static_cast<int>( nMode ) )->setChecked( true );
}

//-----------------------------------------------------------------------------
// Purpose: The axis is a world axis here, or zero for the face's normal (the view fills it in).
//-----------------------------------------------------------------------------
vt::map::DispBrush_t CMapFaceEdit::GetBrush() const
{
	vt::map::DispBrush_t brush;
	brush.m_flRadius = m_pRadius->value();
	brush.m_flAmount = GetDispPaintMode() == DispPaintMode_t::DISP_PAINT_ALPHA ? m_pAlphaValue->value() : m_pAmount->value();
	brush.m_nEffect = static_cast<vt::map::PaintEffect_t>( m_pEffect->currentData().toInt() );
	brush.m_bSoftEdge = m_pSoftEdge->isChecked();
	brush.m_bSpatial = m_pSpatial->isChecked();
	brush.m_nVertexRadius = m_pVertexRadius->value();
	brush.m_bSubdivNormal = m_pAxis->currentData().toInt() == -2;
	if ( GetDispPaintMode() == DispPaintMode_t::DISP_PAINT_SCULPT )
	{
		brush.m_flAmount = 1;
		brush.m_bSpatial = true;
	}
	brush.m_Axis = {};
	if ( const int nAxis = m_pAxis->currentData().toInt(); nAxis >= 0 )
	{
		brush.m_Axis[ static_cast<std::size_t>( nAxis ) ] = 1.0;
	}
	else if ( m_PaintNormal )
	{
		brush.m_Axis = *m_PaintNormal;
	}
	if ( GetDispPaintMode() == DispPaintMode_t::DISP_PAINT_SCULPT )
	{
		brush.m_Axis = m_PaintNormal.value_or( vt::map::Point_t{} );
	}
	return brush;
}

//-----------------------------------------------------------------------------
// Purpose: The Sculpt panel's documented offsets, bounds and cross-section.
//-----------------------------------------------------------------------------
vt::map::SculptBrush_t CMapFaceEdit::GetSculptBrush() const
{
	vt::map::SculptBrush_t sculpt;
	sculpt.m_bCarve = m_pSculptKind->currentIndex() == 1;
	sculpt.m_bAttenuated = m_pSculptBounds->currentIndex() == 0;
	sculpt.m_bAdaptive = m_pSculptOffset->currentIndex() == 1;
	sculpt.m_bTowardsCentre = GetSculptDirection() == 3;
	sculpt.m_flDistance = m_pSculptDistance->value();
	sculpt.m_flPercent = m_pSculptPercent->value() / 100.0;
	sculpt.m_flSmoothing = m_pSculptSmoothing->value() / 100.0;
	sculpt.m_flFalloffPosition = m_pFalloffPosition->value() / 100.0;
	sculpt.m_flFalloffFinal = m_pFalloffFinal->value() / 100.0;
	sculpt.m_Profile = m_pProfile->GetProfile();
	return sculpt;
}

//-----------------------------------------------------------------------------
// Purpose: X, Y, Z, Brush Center, Screen, or the picked face normal.
//-----------------------------------------------------------------------------
int CMapFaceEdit::GetSculptDirection() const
{
	return m_pSculptDirection->currentIndex();
}

//-----------------------------------------------------------------------------
// Purpose: Whether the stored disabled vertices should be marked in the selected grids.
//-----------------------------------------------------------------------------
bool CMapFaceEdit::IsCollapsibleShown() const
{
	return m_pCollapsible->isChecked();
}

//-----------------------------------------------------------------------------
// Purpose: Whether painting is restricted to the selected displacement faces.
//-----------------------------------------------------------------------------
bool CMapFaceEdit::IsSelectedOnly() const
{
	return m_pSelectedOnly->isChecked();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapFaceEdit::IsBrushAlongFaceNormal() const
{
	return m_pAxis->currentData().toInt() == -1 && !m_PaintNormal;
}

//-----------------------------------------------------------------------------
// Purpose: Alt+right-click's face: Face Normal then means its normal for every displacement.
//-----------------------------------------------------------------------------
void CMapFaceEdit::SetPaintNormal( const vt::map::Point_t &normal )
{
	m_PaintNormal = normal;
	m_pAxis->setCurrentIndex( m_pAxis->findData( -1 ) );
	m_pAxis->setItemText( 0, tr( "Face Normal (picked)" ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapFaceEdit::IsAutosew() const
{
	return m_pAutosew->isChecked();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapFaceEdit::IsGridMasked() const
{
	return m_pGridMask->isChecked();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CMapFaceEdit::IsSelectMasked() const
{
	return m_pSelectMask->isChecked();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
double CMapFaceEdit::GetBrushRadius() const
{
	return m_pRadius->value();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapFaceEdit::SetBrushRadius( double flRadius )
{
	m_pRadius->setValue( flRadius );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CMapFaceEdit::GetDispPower() const
{
	return m_pPower->value();
}

//-----------------------------------------------------------------------------
// Purpose: Painting belongs to the visible Displacement sheet, independently of its window
//          or side-panel placement and of which window has keyboard focus.
//-----------------------------------------------------------------------------
bool CMapFaceEdit::IsDisplacementTabVisible() const
{
	return isVisible() && m_pTabs->currentIndex() == 1;
}

//-----------------------------------------------------------------------------
// Purpose: Restore the view cursor when the sheet is shown.
//-----------------------------------------------------------------------------
void CMapFaceEdit::showEvent( QShowEvent *pEvent )
{
	QWidget::showEvent( pEvent );
	emit PaintModeChanged();
}

//-----------------------------------------------------------------------------
// Purpose: A hidden paint sheet cannot leave the map in a painting mode.
//-----------------------------------------------------------------------------
void CMapFaceEdit::hideEvent( QHideEvent *pEvent )
{
	SetDispPaintMode( DispPaintMode_t::DISP_PAINT_NONE );
	QWidget::hideEvent( pEvent );
	emit PaintModeChanged();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapFaceEdit::ShowTab( int nTab )
{
	m_pTabs->setCurrentIndex( nTab );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
FaceEditMode_t CMapFaceEdit::GetMode() const
{
	return static_cast<FaceEditMode_t>( m_pMode->currentData().toInt() );
}

//-----------------------------------------------------------------------------
// Purpose: Display a selected or newly chosen material. A mixed selection is empty without
//          changing the editor's independent current material used by Apply.
//-----------------------------------------------------------------------------
void CMapFaceEdit::ShowMaterial( const QString &szName )
{
	m_pTexture->setText( szName );
	const auto &game = m_Editor.GetDocument().GetGame();
	const QString szGame = game ? QString::fromStdString( game->m_GameDir.string() ) : QString{};
	if ( szName == m_szPictureName && szGame == m_szPictureGame )
		return;
	m_szPictureName = szName;
	m_szPictureGame = szGame;
	m_pTexturePicture->clear();
	m_pTextureSize->clear();
	m_pPictureLoader->Cancel();
	if ( game && !szName.isEmpty() )
		m_pPictureLoader->Request( *game, szName );
}

//-----------------------------------------------------------------------------
// Purpose: A field blank (its "differs" minimum) where the faces don't agree.
//-----------------------------------------------------------------------------
void CMapFaceEdit::Refresh()
{
	const vt::map::CScene *pScene = m_Editor.GetDocument().GetScene();
	const std::vector<vt::map::FaceRef_t> &faces = m_Editor.GetSelectedFaces();
	m_bFilling = true;
	std::optional<QString> szMaterial;
	std::optional<double> flScaleX, flScaleY, flShiftX, flShiftY, flRotation;
	std::optional<int> nLightmap;
	std::optional<bool> bWorld;
	std::array<std::optional<double>, 6> axes;
	bool bFirst = true;
	auto common = [ & ]( auto &value, auto flNow ) {
		if ( bFirst )
		{
			value = flNow;
		}
		else if ( value && *value != flNow )
		{
			value.reset();
		}
	};
	for ( const vt::map::FaceRef_t &face : faces )
	{
		if ( !pScene || face.m_nSolid >= pScene->m_Map.m_Solids.size() || face.m_nSide >= pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides.size() )
		{
			continue;
		}
		const vt::map::Side_t &side = pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ];
		common( szMaterial, QString::fromUtf8( side.m_szMaterial.data(), static_cast<qsizetype>( side.m_szMaterial.size() ) ).toLower() );
		common( flScaleX, side.m_UAxis.m_flScale );
		common( flScaleY, side.m_VAxis.m_flScale );
		common( flShiftX, side.m_UAxis.m_flShift );
		common( flShiftY, side.m_VAxis.m_flShift );
		common( flRotation, side.m_flRotation );
		common( nLightmap, side.m_nLightmapScale );
		for ( std::size_t c = 0; c < 3; c++ )
		{
			common( axes[ c ], side.m_UAxis.m_Axis[ c ] );
			common( axes[ c + 3 ], side.m_VAxis.m_Axis[ c ] );
		}
		const vt::map::FaceGeometry_t *pFace = pScene->m_Solids[ face.m_nSolid ].FindFace( face.m_nSide );
		common( bWorld, pFace && vt::map::IsWorldAligned( side, pFace->m_Plane.m_Normal ) );
		bFirst = false;
	}
	ShowMaterial( faces.empty() ? m_Editor.GetCurrentMaterial() : szMaterial.value_or( QString{} ) );
	auto show = []( QDoubleSpinBox *pSpin, const std::optional<double> &value ) { pSpin->setValue( value.value_or( pSpin->minimum() ) ); };
	show( m_pScaleX, flScaleX );
	show( m_pScaleY, flScaleY );
	show( m_pShiftX, flShiftX );
	show( m_pShiftY, flShiftY );
	show( m_pRotation, flRotation );
	m_pLightmap->setValue( nLightmap.value_or( 0 ) );
	for ( std::size_t i = 0; i < axes.size(); i++ )
	{
		m_AxisEdits[ i ]->setText( axes[ i ] ? QString::number( *axes[ i ], 'g', 6 ) : QString{} );
		m_AxisEdits[ i ]->setModified( false );
	}
	m_pAlignWorld->setChecked( bWorld.value_or( false ) );
	m_pAlignFace->setChecked( bWorld && !*bWorld );
	// The Displacement tab shows the selected displacements' power and elevation when they agree.
	std::optional<int> nPower, nFlags;
	std::optional<double> flElevation;
	bFirst = true;
	for ( const vt::map::FaceRef_t &face : pScene ? vt::map::DisplacementFaces( *pScene, faces ) : std::vector<vt::map::FaceRef_t>{} )
	{
		const vt::map::DispInfo_t &disp = *pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ].m_pDisp;
		common( nPower, disp.m_nPower );
		common( flElevation, disp.m_flElevation );
		common( nFlags, disp.m_nFlags );
		bFirst = false;
	}
	m_pNoPhysics->setChecked( nFlags && ( *nFlags & vt::map::DISP_FLAG_NO_PHYSICS ) );
	m_pNoHull->setChecked( nFlags && ( *nFlags & vt::map::DISP_FLAG_NO_HULL ) );
	m_pNoRay->setChecked( nFlags && ( *nFlags & vt::map::DISP_FLAG_NO_RAY ) );
	if ( nPower )
	{
		m_pPower->setValue( *nPower );
	}
	if ( flElevation )
	{
		m_pElevation->setValue( *flElevation );
	}
	m_bFilling = false;
	RefreshSmoothingGroups();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapFaceEdit::LiftFrom( const vt::map::Side_t &side )
{
	m_bFilling = true;
	m_pScaleX->setValue( side.m_UAxis.m_flScale );
	m_pScaleY->setValue( side.m_VAxis.m_flScale );
	m_pShiftX->setValue( side.m_UAxis.m_flShift );
	m_pShiftY->setValue( side.m_VAxis.m_flShift );
	m_pRotation->setValue( side.m_flRotation );
	m_pLightmap->setValue( side.m_nLightmapScale );
	m_bFilling = false;
	m_Editor.SetCurrentMaterial( QString::fromUtf8( side.m_szMaterial.data(), static_cast<qsizetype>( side.m_szMaterial.size() ) ) );
	ShowMaterial( m_Editor.GetCurrentMaterial() );
}

//-----------------------------------------------------------------------------
// Purpose: See MapFaceEdit.h.
//-----------------------------------------------------------------------------
void CMapFaceEdit::ApplyScaleTo( vt::map::Side_t &side ) const
{
	if ( m_pScaleX->value() > m_pScaleX->minimum() )
		side.m_UAxis.m_flScale = m_pScaleX->value();
	if ( m_pScaleY->value() > m_pScaleY->minimum() )
		side.m_VAxis.m_flScale = m_pScaleY->value();
}

//-----------------------------------------------------------------------------
// Purpose: The sheet's values (those it has) onto a side.
//-----------------------------------------------------------------------------
void CMapFaceEdit::ApplyValuesTo( vt::map::Side_t &side ) const
{
	auto has = []( const QDoubleSpinBox *pSpin ) { return pSpin->value() > pSpin->minimum(); };
	if ( has( m_pScaleX ) )
	{
		side.m_UAxis.m_flScale = m_pScaleX->value();
	}
	if ( has( m_pScaleY ) )
	{
		side.m_VAxis.m_flScale = m_pScaleY->value();
	}
	if ( has( m_pShiftX ) )
	{
		side.m_UAxis.m_flShift = m_pShiftX->value();
	}
	if ( has( m_pShiftY ) )
	{
		side.m_VAxis.m_flShift = m_pShiftY->value();
	}
	if ( m_pLightmap->value() > 0 )
	{
		side.m_nLightmapScale = m_pLightmap->value();
	}
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapFaceEdit::FieldChanged( const QString &szName, const std::function<void( vt::map::Side_t & )> &pfnSet )
{
	m_Editor.EditSelectedFaces( szName, [ pfnSet ]( vt::map::Side_t &side, const vt::map::Point_t &, const std::vector<vt::map::Point_t> & ) { pfnSet( side ); } );
}

//-----------------------------------------------------------------------------
// Purpose: Treated as one, the faces share one extent (a texture fitted across them all);
//          else each is justified on its own.
//-----------------------------------------------------------------------------
void CMapFaceEdit::Justify( vt::map::Justify_t nHow )
{
	const bool bAsOne = m_pTreatAsOne->isChecked();
	const vt::map::CScene *pScene = m_Editor.GetDocument().GetScene();
	std::optional<vt::map::TexelExtent_t> shared;
	if ( bAsOne && pScene )
	{
		// The first face's axes measure them all.
		for ( const vt::map::FaceRef_t &face : m_Editor.GetSelectedFaces() )
		{
			const vt::map::FaceGeometry_t *pFace = face.m_nSolid < pScene->m_Solids.size() ? pScene->m_Solids[ face.m_nSolid ].FindFace( face.m_nSide ) : nullptr;
			if ( !pFace )
			{
				continue;
			}
			const vt::map::Side_t &side = pScene->m_Map.m_Solids[ face.m_nSolid ].m_Sides[ face.m_nSide ];
			const vt::map::TexelExtent_t extent = vt::map::ExtentOf( shared ? pScene->m_Map.m_Solids[ m_Editor.GetSelectedFaces().front().m_nSolid ].m_Sides[ m_Editor.GetSelectedFaces().front().m_nSide ] : side, pFace->m_Points );
			if ( !shared )
			{
				shared = extent;
				continue;
			}
			shared->m_flMinU = std::min( shared->m_flMinU, extent.m_flMinU );
			shared->m_flMaxU = std::max( shared->m_flMaxU, extent.m_flMaxU );
			shared->m_flMinV = std::min( shared->m_flMinV, extent.m_flMinV );
			shared->m_flMaxV = std::max( shared->m_flMaxV, extent.m_flMaxV );
		}
	}
	m_Editor.EditSelectedFaces( tr( "Justify" ), [ this, nHow, shared ]( vt::map::Side_t &side, const vt::map::Point_t &, const std::vector<vt::map::Point_t> &points ) {
		const std::array<int, 2> size = m_Editor.GetMaterialSize( side.m_nMaterial );
		vt::map::Justify( side, nHow, shared.value_or( vt::map::ExtentOf( side, points ) ), size[ 0 ], size[ 1 ] );
	} );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapFaceEdit::Align( bool bWorld )
{
	m_Editor.EditSelectedFaces( bWorld ? tr( "Align to World" ) : tr( "Align to Face" ), [ bWorld ]( vt::map::Side_t &side, const vt::map::Point_t &normal, const std::vector<vt::map::Point_t> & ) { vt::map::SetAlignment( side, normal, bWorld ); } );
}
