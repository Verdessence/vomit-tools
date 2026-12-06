//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: The Radar Generator (MapRadar.h).
//
//===========================================================================//
#include "MapRadar.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "FileDialogs.h"
#include "ImageExportForm.h"
#include "ImageFiles.h"
#include "map/Cordon.h"
#include "map/MapDocument.h"
#include "map/MapEditor.h"
#include "map/MapRenderData.h"
#include "map/Raster.h"
#include "map/Scene.h"
#include "map/ViewCamera.h"
#include "texture/Vtf.h"

namespace
{

// The preview widget's smallest size.
constexpr int PREVIEW_SIZE = 512;
// The preview is drawn this big at most, to zoom into; the radar saved at its own size.
constexpr int PREVIEW_MOST = 1024;
// Each wheel step zooms by this much; the zoom stays between these (screen pixels a pixel).
constexpr double ZOOM_STEP = 1.25;
constexpr double ZOOM_LEAST = 0.05;
constexpr double ZOOM_MOST = 32.0;

//-----------------------------------------------------------------------------
// Purpose: A button's face filled with its colour.
//-----------------------------------------------------------------------------
void ShowColor( QPushButton *pButton, const std::array<std::uint8_t, 3> &color )
{
	QPixmap swatch( 28, 14 );
	swatch.fill( QColor( color[ 0 ], color[ 1 ], color[ 2 ] ) );
	pButton->setIcon( QIcon( swatch ) );
	pButton->setIconSize( swatch.size() );
}

//-----------------------------------------------------------------------------
// Purpose: Bytes to a file, its folders made first. An error, or empty.
//-----------------------------------------------------------------------------
QString WriteFile( const QString &szPath, const QByteArray &data )
{
	if ( !QDir().mkpath( QFileInfo( szPath ).absolutePath() ) )
		return QCoreApplication::translate( "CMapRadarDialog", "Couldn't make the folder for %1." ).arg( QDir::toNativeSeparators( szPath ) );
	QFile file( szPath );
	if ( !file.open( QIODevice::WriteOnly ) || file.write( data ) != data.size() )
		return QCoreApplication::translate( "CMapRadarDialog", "Couldn't write %1." ).arg( QDir::toNativeSeparators( szPath ) );
	return {};
}

} // namespace

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CRadarPreview::CRadarPreview( QWidget *pParent )
	: QWidget( pParent )
{
	setCursor( Qt::OpenHandCursor );
}

//-----------------------------------------------------------------------------
// Purpose: A picture of another size (the Size choice) starts fitted again.
//-----------------------------------------------------------------------------
void CRadarPreview::SetImage( const QImage &image )
{
	if ( image.size() != m_Image.size() )
	{
		m_flZoom = 0.0;
		m_Centre = QPointF( image.width(), image.height() ) / 2.0;
	}
	m_Image = image;
	update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CRadarPreview::Fit()
{
	m_flZoom = 0.0;
	m_Centre = QPointF( m_Image.width(), m_Image.height() ) / 2.0;
	update();
}

//-----------------------------------------------------------------------------
// Purpose: Screen pixels per picture pixel: the zoom, or what fits the widget.
//-----------------------------------------------------------------------------
double CRadarPreview::Scale() const
{
	if ( m_flZoom > 0.0 || m_Image.isNull() )
		return m_flZoom > 0.0 ? m_flZoom : 1.0;
	return std::min( width() / static_cast<double>( m_Image.width() ), height() / static_cast<double>( m_Image.height() ) );
}

//-----------------------------------------------------------------------------
// Purpose: Where the picture's top-left corner is drawn.
//-----------------------------------------------------------------------------
QPointF CRadarPreview::Origin() const
{
	const QPointF centre = m_flZoom > 0.0 ? m_Centre : QPointF( m_Image.width(), m_Image.height() ) / 2.0;
	return QPointF( width(), height() ) / 2.0 - centre * Scale();
}

//-----------------------------------------------------------------------------
// Purpose: The point under at stays under it.
//-----------------------------------------------------------------------------
void CRadarPreview::ZoomAt( QPointF at, double flFactor )
{
	if ( m_Image.isNull() )
		return;
	const double flOld = Scale();
	const QPointF picture = ( at - Origin() ) / flOld;
	const double flNew = std::clamp( flOld * flFactor, ZOOM_LEAST, ZOOM_MOST );
	m_flZoom = flNew;
	m_Centre = picture - ( at - QPointF( width(), height() ) / 2.0 ) / flNew;
	update();
}

//-----------------------------------------------------------------------------
// Purpose: Smooth while smaller than its pixels; each pixel a square once bigger, to check
//          the outlines and walls pixel by pixel.
//-----------------------------------------------------------------------------
void CRadarPreview::paintEvent( QPaintEvent * )
{
	QPainter painter( this );
	painter.fillRect( rect(), QColor( 70, 70, 70 ) );
	for ( int y = 0; y < height(); y += 8 )
		for ( int x = ( y / 8 ) % 2 * 8; x < width(); x += 16 )
			painter.fillRect( x, y, 8, 8, QColor( 90, 90, 90 ) );
	if ( m_Image.isNull() )
		return;
	const double flScale = Scale();
	painter.setRenderHint( QPainter::SmoothPixmapTransform, flScale < 1.0 );
	painter.drawImage( QRectF( Origin(), QSizeF( m_Image.size() ) * flScale ), m_Image );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CRadarPreview::wheelEvent( QWheelEvent *pEvent )
{
	const double flSteps = pEvent->angleDelta().y() / 120.0;
	if ( flSteps != 0.0 )
		ZoomAt( pEvent->position(), std::pow( ZOOM_STEP, flSteps ) );
	pEvent->accept();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CRadarPreview::mousePressEvent( QMouseEvent *pEvent )
{
	if ( m_flZoom <= 0.0 )
	{
		m_flZoom = Scale();
		m_Centre = QPointF( m_Image.width(), m_Image.height() ) / 2.0;
	}
	m_DragFrom = pEvent->position();
	m_CentreFrom = m_Centre;
	setCursor( Qt::ClosedHandCursor );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CRadarPreview::mouseMoveEvent( QMouseEvent *pEvent )
{
	if ( !( pEvent->buttons() & ( Qt::LeftButton | Qt::MiddleButton ) ) )
		return;
	m_Centre = m_CentreFrom - ( pEvent->position() - m_DragFrom ) / Scale();
	update();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CRadarPreview::mouseReleaseEvent( QMouseEvent * )
{
	setCursor( Qt::OpenHandCursor );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CRadarPreview::mouseDoubleClickEvent( QMouseEvent * )
{
	Fit();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
CMapRadarDialog::CMapRadarDialog( CMapEditor &editor, QWidget *pParent )
	: QDialog( pParent ),
	  m_Editor( editor )
{
	setObjectName( QStringLiteral( "mapRadarDialog" ) );
	setWindowTitle( tr( "Radar Generator" ) );

	m_pPreview = new CRadarPreview;
	m_pPreview->setObjectName( QStringLiteral( "mapRadarPreview" ) );
	m_pPreview->setMinimumSize( PREVIEW_SIZE, PREVIEW_SIZE );
	m_pPreview->setToolTip( tr( "Wheel to zoom, drag to move, double-click to fit" ) );

	auto *pForm = new QFormLayout;
	m_pStyle = new QComboBox;
	m_pStyle->setObjectName( QStringLiteral( "mapRadarStyle" ) );
	m_pStyle->addItem( tr( "Layout" ), static_cast<int>( RadarStyle_t::RADAR_STYLE_LAYOUT ) );
	m_pStyle->addItem( tr( "Textured" ), static_cast<int>( RadarStyle_t::RADAR_STYLE_TEXTURED ) );
	m_pStyle->setToolTip( tr( "Layout: the floors lighter the higher, walls dark. Textured: the map as the 3D view shows it, from straight above." ) );
	pForm->addRow( tr( "Style" ), m_pStyle );
	m_pArea = new QComboBox;
	m_pArea->setObjectName( QStringLiteral( "mapRadarArea" ) );
	m_pArea->addItem( tr( "Whole map" ), static_cast<int>( RadarArea_t::RADAR_AREA_MAP ) );
	m_pArea->addItem( tr( "Selection" ), static_cast<int>( RadarArea_t::RADAR_AREA_SELECTION ) );
	m_pArea->addItem( tr( "Cordon" ), static_cast<int>( RadarArea_t::RADAR_AREA_CORDON ) );
	m_pArea->setToolTip( tr( "What the square picture is fitted round. The whole map leaves out the 3D skybox and tool brushes." ) );
	pForm->addRow( tr( "Area" ), m_pArea );
	m_pSize = new QComboBox;
	m_pSize->setObjectName( QStringLiteral( "mapRadarSize" ) );
	for ( const int nSize : { 512, 1024, 2048 } )
		m_pSize->addItem( QStringLiteral( "%1 × %1" ).arg( nSize ), nSize );
	m_pSize->setCurrentIndex( 1 );
	m_pSize->setToolTip( tr( "CS:S's own radars are 1024 pixels a side" ) );
	pForm->addRow( tr( "Size" ), m_pSize );
	m_pMargin = new QSpinBox;
	m_pMargin->setObjectName( QStringLiteral( "mapRadarMargin" ) );
	m_pMargin->setRange( 0, 4096 );
	m_pMargin->setSingleStep( 16 );
	m_pMargin->setValue( 64 );
	m_pMargin->setSuffix( tr( " units" ) );
	pForm->addRow( tr( "Margin" ), m_pMargin );
	m_pLow = new QSpinBox;
	m_pLow->setObjectName( QStringLiteral( "mapRadarLow" ) );
	m_pHigh = new QSpinBox;
	m_pHigh->setObjectName( QStringLiteral( "mapRadarHigh" ) );
	for ( QSpinBox *pSpin : { m_pLow, m_pHigh } )
	{
		pSpin->setRange( -65536, 65536 );
		pSpin->setSingleStep( 16 );
		pSpin->setKeyboardTracking( false );
	}
	m_pHigh->setToolTip( tr( "Everything above is left out: set it under the roofs to see inside" ) );
	auto *pHeights = new QHBoxLayout;
	pHeights->addWidget( m_pLow );
	pHeights->addWidget( new QLabel( tr( "to" ) ) );
	pHeights->addWidget( m_pHigh );
	pForm->addRow( tr( "Heights" ), pHeights );
	auto *pHeightButtons = new QHBoxLayout;
	auto *pFit = new QPushButton( tr( "Fit" ) );
	pFit->setObjectName( QStringLiteral( "mapRadarFitHeights" ) );
	pFit->setToolTip( tr( "The area's lowest and highest points" ) );
	connect( pFit, &QPushButton::clicked, this, &CMapRadarDialog::FitHeights );
	auto *pCut = new QPushButton( tr( "From 2D Cut" ) );
	pCut->setObjectName( QStringLiteral( "mapRadarCutHeights" ) );
	pCut->setToolTip( tr( "The heights the 2D Cut panel keeps (its Z)" ) );
	connect( pCut, &QPushButton::clicked, this, &CMapRadarDialog::TakeCutHeights );
	pHeightButtons->addWidget( pFit );
	pHeightButtons->addWidget( pCut );
	pForm->addRow( QString{}, pHeightButtons );
	m_pOutlines = new QCheckBox( tr( "Outline walls and ledges" ) );
	m_pOutlines->setObjectName( QStringLiteral( "mapRadarOutlines" ) );
	m_pOutlines->setChecked( true );
	pForm->addRow( QString{}, m_pOutlines );
	m_pToolTextures = new QCheckBox( tr( "Tool textures" ) );
	m_pToolTextures->setObjectName( QStringLiteral( "mapRadarToolTextures" ) );
	m_pToolTextures->setToolTip( tr( "Nodraw, clips, triggers and the skybox's brushes drawn too (a skybox's roof covers everything under a top over it)" ) );
	pForm->addRow( QString{}, m_pToolTextures );
	auto *pColors = new QHBoxLayout;
	m_pLowColor = new QPushButton( tr( "Low" ) );
	m_pHighColor = new QPushButton( tr( "High" ) );
	m_pLowColor->setToolTip( tr( "The lowest floor's colour (Layout)" ) );
	m_pHighColor->setToolTip( tr( "The highest floor's colour (Layout)" ) );
	ShowColor( m_pLowColor, m_Look.m_Low );
	ShowColor( m_pHighColor, m_Look.m_High );
	connect( m_pLowColor, &QPushButton::clicked, this, [ this ] { PickColor( m_Look.m_Low, m_pLowColor ); } );
	connect( m_pHighColor, &QPushButton::clicked, this, [ this ] { PickColor( m_Look.m_High, m_pHighColor ); } );
	pColors->addWidget( m_pLowColor );
	pColors->addWidget( m_pHighColor );
	pForm->addRow( tr( "Floors" ), pColors );
	m_pPlace = new QLabel;
	m_pPlace->setObjectName( QStringLiteral( "mapRadarPlace" ) );
	m_pPlace->setTextInteractionFlags( Qt::TextSelectableByMouse );
	m_pPlace->setForegroundRole( QPalette::PlaceholderText );
	pForm->addRow( QString{}, m_pPlace );

	auto *pButtons = new QDialogButtonBox( QDialogButtonBox::Close );
	auto *pGame = pButtons->addButton( tr( "Save to Game…" ), QDialogButtonBox::AcceptRole );
	pGame->setObjectName( QStringLiteral( "mapRadarSaveGame" ) );
	pGame->setToolTip( tr( "resource/overviews/<map>.txt, and materials/overviews/<map>.vmt and <map>_radar.vmt with their textures, in a game folder" ) );
	auto *pImage = pButtons->addButton( tr( "Save Image…" ), QDialogButtonBox::ActionRole );
	pImage->setObjectName( QStringLiteral( "mapRadarSaveImage" ) );
	disconnect( pButtons, &QDialogButtonBox::accepted, this, nullptr );
	connect( pGame, &QPushButton::clicked, this, &CMapRadarDialog::SaveToGame );
	connect( pImage, &QPushButton::clicked, this, &CMapRadarDialog::SaveImage );
	connect( pButtons, &QDialogButtonBox::rejected, this, &QDialog::reject );

	auto *pSide = new QVBoxLayout;
	pSide->addLayout( pForm );
	pSide->addStretch();
	pSide->addWidget( pButtons );
	auto *pLayout = new QHBoxLayout( this );
	pLayout->addWidget( m_pPreview, 1 );
	pLayout->addLayout( pSide );

	// The preview is drawn again a moment after the last change.
	m_pTimer = new QTimer( this );
	m_pTimer->setSingleShot( true );
	m_pTimer->setInterval( 120 );
	connect( m_pTimer, &QTimer::timeout, this, &CMapRadarDialog::UpdatePreview );
	for ( QComboBox *pBox : { m_pStyle, m_pSize } )
		connect( pBox, &QComboBox::currentIndexChanged, this, &CMapRadarDialog::Changed );
	connect( m_pArea, &QComboBox::currentIndexChanged, this, [ this ] {
		FitHeights();
		Changed();
	} );
	for ( QSpinBox *pSpin : { m_pMargin, m_pLow, m_pHigh } )
		connect( pSpin, &QSpinBox::valueChanged, this, &CMapRadarDialog::Changed );
	for ( QCheckBox *pCheck : { m_pOutlines, m_pToolTextures } )
		connect( pCheck, &QCheckBox::toggled, this, &CMapRadarDialog::Changed );
	FitHeights();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRadarDialog::showEvent( QShowEvent *pEvent )
{
	QDialog::showEvent( pEvent );
	Changed();
}

//-----------------------------------------------------------------------------
// Purpose: The box the picture is fitted round, and the heights it starts from.
//-----------------------------------------------------------------------------
vt::map::Box_t CMapRadarDialog::Area() const
{
	const CMapDocument &document = m_Editor.GetDocument();
	const vt::map::CScene *pScene = document.GetScene();
	if ( !pScene )
		return {};
	switch ( static_cast<RadarArea_t>( m_pArea->currentData().toInt() ) )
	{
		case RadarArea_t::RADAR_AREA_SELECTION:
			if ( const vt::map::Box_t box = document.GetSelectionBounds(); !box.IsEmpty() )
				return box;
			break;
		case RadarArea_t::RADAR_AREA_CORDON:
		{
			vt::map::Box_t box;
			for ( const vt::map::Box_t &cordon : vt::map::ActiveCordonBoxes( pScene->m_Map ) )
				box.Add( cordon );
			if ( !box.IsEmpty() )
				return box;
			break;
		}
		case RadarArea_t::RADAR_AREA_MAP: break;
	}
	return vt::map::RadarArea( *pScene, [ &document ]( std::uint32_t n ) { return document.IsShown( n ); } );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
int CMapRadarDialog::Size() const
{
	return m_pSize->currentData().toInt();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
vt::map::RadarPlace_t CMapRadarDialog::GetPlace( int nSize ) const
{
	return vt::map::PlaceRadar( Area(), nSize, m_pMargin->value() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CMapRadarDialog::GetMapName() const
{
	const QString szPath = m_Editor.GetPath();
	return szPath.isEmpty() ? QStringLiteral( "untitled" ) : QFileInfo( szPath ).completeBaseName();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRadarDialog::FitHeights()
{
	const vt::map::Box_t area = Area();
	if ( area.IsEmpty() )
		return;
	const QSignalBlocker blockLow( m_pLow ), blockHigh( m_pHigh );
	m_pLow->setValue( static_cast<int>( std::floor( area.m_Mins[ 2 ] ) ) );
	m_pHigh->setValue( static_cast<int>( std::ceil( area.m_Maxs[ 2 ] ) ) );
	Changed();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRadarDialog::TakeCutHeights()
{
	const MapViewCut_t &cut = m_Editor.GetSettings().m_Cut2D;
	if ( !cut.m_bOn[ 2 ] )
		return;
	const QSignalBlocker blockLow( m_pLow ), blockHigh( m_pHigh );
	m_pLow->setValue( static_cast<int>( std::floor( cut.m_flMin[ 2 ] ) ) );
	m_pHigh->setValue( static_cast<int>( std::ceil( cut.m_flMax[ 2 ] ) ) );
	Changed();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRadarDialog::Changed()
{
	const vt::map::RadarPlace_t place = GetPlace( Size() );
	m_pPlace->setText( tr( "pos_x %1, pos_y %2, scale %3" ).arg( std::lround( place.m_flPosX ) ).arg( std::lround( place.m_flPosY ) ).arg( place.m_flScale, 0, 'g', 4 ) );
	if ( isVisible() )
		m_pTimer->start();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRadarDialog::UpdatePreview()
{
	m_pPreview->SetImage( Render( std::min( Size(), PREVIEW_MOST ) ) );
}

//-----------------------------------------------------------------------------
// Purpose: The layout from the map's floors, or the map drawn from straight above with
//          everything over the top height behind the camera; outlines from the floors either way.
//-----------------------------------------------------------------------------
QImage CMapRadarDialog::Render( int nSize ) const
{
	const CMapDocument &document = m_Editor.GetDocument();
	const vt::map::CScene *pScene = document.GetScene();
	if ( !pScene || nSize <= 0 )
		return {};
	const vt::map::RadarPlace_t place = GetPlace( nSize );
	const double flLow = std::min( m_pLow->value(), m_pHigh->value() );
	const double flHigh = std::max( m_pLow->value(), m_pHigh->value() );
	const auto shown = [ &document ]( std::uint32_t n ) { return document.IsShown( n ); };
	const bool bTools = m_pToolTextures->isChecked();
	const vt::map::RadarHeights_t heights = vt::map::RadarHeights( *pScene, place, nSize, flLow, flHigh, shown, bTools );
	vt::map::RadarLook_t look = m_Look;
	look.m_bOutlines = m_pOutlines->isChecked();
	if ( static_cast<RadarStyle_t>( m_pStyle->currentData().toInt() ) == RadarStyle_t::RADAR_STYLE_LAYOUT )
		return ToQImage( vt::map::DrawRadarLayout( heights, look ) );

	const MapFrame_t frame = m_Editor.GetRenderData().GetShared();
	if ( !frame.m_pScene || !frame.m_pMaterials )
		return ToQImage( vt::map::DrawRadarLayout( heights, look ) );
	vt::map::RasterScene_t scene = frame.MakeScene();
	// The selection isn't part of the radar, nor are the editor's own boxes and icons for
	// point entities: of those, only what shows a model in the game is kept.
	std::vector<std::uint8_t> flags( scene.m_ObjectFlags.begin(), scene.m_ObjectFlags.end() );
	const vt::map::CScene &drawn = *frame.m_pScene;
	for ( std::uint32_t n = 0; n < flags.size(); n++ )
	{
		flags[ n ] &= static_cast<std::uint8_t>( ~vt::map::RASTER_OBJECT_SELECTED );
		if ( n >= drawn.GetObjectCount() || drawn.IsSolidObject( n ) )
			continue;
		const std::size_t nEntity = drawn.GetIndex( n );
		if ( nEntity >= drawn.m_Entities.size() || !drawn.m_Entities[ nEntity ].m_bPoint )
			continue;
		const vt::map::Entity_t &entity = drawn.m_Map.m_Entities[ nEntity ];
		const std::string_view szModel = entity.GetValue( "model" );
		const bool bModel = szModel.size() > 4 && ( szModel.ends_with( ".mdl" ) || szModel.ends_with( ".MDL" ) );
		if ( !bModel && !entity.GetClassname().starts_with( "prop_" ) )
			flags[ n ] &= static_cast<std::uint8_t>( ~vt::map::RASTER_OBJECT_SHOWN );
	}
	scene.m_ObjectFlags = flags;
	const double flSide = place.m_flScale * nSize;
	vt::map::CViewCamera camera;
	camera.m_nWidth = nSize;
	camera.m_nHeight = nSize;
	camera.LookAlongAxis( { place.m_flPosX + flSide / 2.0, place.m_flPosY - flSide / 2.0, flHigh }, { 0, 0, -1 }, 1.0 / place.m_flScale, 1.0 );
	// The eye just over the top height and the far plane at the bottom: what lies outside is cut.
	camera.m_flNear = 1.0;
	camera.m_Eye[ 2 ] = flHigh + camera.m_flNear;
	camera.m_flFar = flHigh - flLow + 2.0 * camera.m_flNear;
	vt::map::RasterOptions_t options;
	options.m_Shade.m_nMode = vt::map::RasterMode_t::RASTER_MODE_TEXTURED;
	options.m_bTransparent = true;
	options.m_bSelectionEdges = false;
	options.m_bToolTextures = bTools;
	options.m_bNodraw = bTools;
	// The views keep the sky when tool textures are hidden, as Hammer++ does, but on a radar
	// toolsskybox and toolsskybox2d are tool brushes like the rest: hidden with them.
	std::vector<vt::map::RasterMaterial_t> materials;
	if ( !bTools )
	{
		materials.assign( scene.m_Materials.begin(), scene.m_Materials.end() );
		for ( vt::map::RasterMaterial_t &material : materials )
			material.m_bTool = material.m_bTool || material.m_Shade.m_bSky;
		scene.m_Materials = materials;
	}
	vt::texture::CImage image;
	vt::map::RenderView( scene, camera, options, image );
	vt::map::DrawRadarOutlines( image, heights, look );
	return ToQImage( image );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRadarDialog::PickColor( std::array<std::uint8_t, 3> &color, QPushButton *pButton )
{
	const QColor picked = QColorDialog::getColor( QColor( color[ 0 ], color[ 1 ], color[ 2 ] ), this );
	if ( !picked.isValid() )
		return;
	color = { static_cast<std::uint8_t>( picked.red() ), static_cast<std::uint8_t>( picked.green() ), static_cast<std::uint8_t>( picked.blue() ) };
	ShowColor( pButton, color );
	Changed();
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CMapRadarDialog::SaveInto( const QString &szFolder ) const
{
	const int nSize = Size();
	const QImage picture = Render( nSize ).convertToFormat( QImage::Format_RGBA8888 );
	if ( picture.isNull() )
		return tr( "There is no map to draw." );
	vt::texture::CImage image( picture.width(), picture.height() );
	for ( int y = 0; y < picture.height(); y++ )
		std::copy_n( picture.constScanLine( y ), static_cast<std::size_t>( picture.width() ) * 4, image.Pixel( 0, y ) );
	vt::texture::VtfWriteOptions_t options;
	options.m_nFormat = vt::texture::VtfFormat_t::DXT5;
	options.m_nFlags = vt::texture::vtf_flag::CLAMPS | vt::texture::vtf_flag::CLAMPT;
	const std::vector<std::byte> vtf = vt::texture::WriteVtf( image, options );
	const QByteArray texture( reinterpret_cast<const char *>( vtf.data() ), static_cast<qsizetype>( vtf.size() ) );
	const QString szMap = GetMapName();
	const std::string szName = szMap.toStdString();
	const QDir folder( szFolder );
	const QString szOverviews = folder.filePath( QStringLiteral( "materials/overviews/" ) );
	QString szError = WriteFile( folder.filePath( QStringLiteral( "resource/overviews/%1.txt" ).arg( szMap ) ), QByteArray::fromStdString( vt::map::RadarOverviewText( szName, GetPlace( nSize ) ) ) );
	// The spectators' overview reads <map>, the HUD's radar <map>_radar: the same picture.
	for ( const QString &szTexture : { szMap, szMap + QStringLiteral( "_radar" ) } )
	{
		if ( szError.isEmpty() )
			szError = WriteFile( szOverviews + szTexture + QStringLiteral( ".vmt" ), QByteArray::fromStdString( vt::map::RadarMaterialText( szTexture.toStdString() ) ) );
		if ( szError.isEmpty() )
			szError = WriteFile( szOverviews + szTexture + QStringLiteral( ".vtf" ), texture );
	}
	return szError;
}

//-----------------------------------------------------------------------------
// Purpose: Into the mounted game's folder unless another is picked; files already there are
//          replaced only when the user says so.
//-----------------------------------------------------------------------------
void CMapRadarDialog::SaveToGame()
{
	const auto &game = m_Editor.GetDocument().GetGame();
	const QString szStart = game ? QString::fromStdString( game->m_GameDir.string() ) : QString{};
	const QString szFolder = AskFolder( this, tr( "Game Folder for the Radar" ), szStart );
	if ( szFolder.isEmpty() )
		return;
	const QString szMap = GetMapName();
	const QString szOverview = QDir( szFolder ).filePath( QStringLiteral( "resource/overviews/%1.txt" ).arg( szMap ) );
	if ( QFileInfo::exists( szOverview ) &&
		QMessageBox::question( this, windowTitle(), tr( "%1 already has a radar there. Replace it?" ).arg( szMap ), QMessageBox::Yes | QMessageBox::Cancel ) != QMessageBox::Yes )
		return;
	if ( const QString szError = SaveInto( szFolder ); !szError.isEmpty() )
	{
		QMessageBox::warning( this, windowTitle(), szError );
		return;
	}
	m_pPlace->setText( tr( "Saved into %1" ).arg( QDir::toNativeSeparators( szFolder ) ) );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CMapRadarDialog::SaveImage()
{
	CImageExportDialog dialog( QStringLiteral( "map/radarPicture/" ), QStringLiteral( "mapRadarImage" ), this );
	if ( dialog.exec() != QDialog::Accepted )
		return;
	dialog.GetForm()->Remember();
	SaveExportedImage( this, [ this ] { return Render( Size() ); }, GetMapName(), QStringLiteral( "_radar" ), dialog.GetForm()->GetOptions() );
}
