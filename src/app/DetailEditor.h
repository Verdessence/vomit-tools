//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Detail types, group and entry cards, messages and an interactive sprite sheet.
//===========================================================================//
#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <QWidget>
#include <QImage>
#include "DetailDocument.h"
#include "detail/Detail.h"
#include "texture/Sheet.h"

class QAction;
class QComboBox;
class QLabel;
class QListWidget;
class QStackedWidget;
class QToolButton;
class CDetailPreview;
class QTreeWidget;
class QLineEdit;
class QScrollArea;
class QVBoxLayout;
class CDetailSheet;

class CDetailEditor : public QWidget
{
	Q_OBJECT
public:
	explicit CDetailEditor( CDetailDocument *pDocument, QWidget *pParent = nullptr );
	[[nodiscard]] CDetailDocument *GetDocument() const { return m_pDocument; }
	void SetContext( vt::material::Reader_t pfnRead, std::vector<std::string> materials, bool bHaveGameFiles = true );
	void SelectType( const QString &szName );
	void SelectNode( vt::detail::NodePath_t path );
	void SetField( const vt::detail::NodePath_t &path, const QString &szKey, const QString &szValue );
	void SetSpriteRect( const vt::detail::NodePath_t &path, const QRectF &rect );
	// A copy of the type, group or entry at path, right after it, its sprites moved by delta (none:
	// beside the original's where there is room). The copy is selected. Ctrl+D, or Ctrl-drag on the sheet.
	void DuplicateNode( const vt::detail::NodePath_t &path, std::optional<QPointF> delta = std::nullopt );
	// Moves every sprite of the type, group or entry at path by delta texels, as one step.
	void MoveSprites( const vt::detail::NodePath_t &path, QPointF delta );
	// Puts copied, pasted or dropped blocks at target: inside it when they belong one level down (an
	// entry on a group, a field on anything), else beside it. With moveFrom, the block moves from
	// there in this file instead. Returns false when they don't fit there.
	bool InsertNodes( std::vector<vt::kv1::CNode> nodes, const vt::detail::NodePath_t &target, bool bAfter, std::optional<vt::detail::NodePath_t> moveFrom = std::nullopt );
	// Ctrl+C and Ctrl+V on the selection.
	void CopySelection();
	void PasteAtSelection();
	// The field at path (its block's path, then its index) on the clipboard; with bAll, every field
	// of its block (not the blocks inside it).
	void CopyField( const vt::detail::NodePath_t &field, bool bAll = false );
	// The field at path set on the blocks beside its own (the other entries of its group, groups of
	// its type...), or with bWholeType on every entry of its type, as one step.
	void SpreadField( const vt::detail::NodePath_t &field, bool bWholeType = false );
	// An entry's world width and height times flFactor, its origin kept.
	void ScaleSprite( const vt::detail::NodePath_t &path, double flFactor );
	bool PackPictures( const vt::detail::NodePath_t &group, const std::map<std::string, vt::texture::CImage> &pictures, const QString &szMaterial, QString *pError = nullptr );
	[[nodiscard]] const auto &GetIssues() const { return m_Issues; }
	[[nodiscard]] QString GetSpriteMaterial() const;
	void SetSpriteMaterial( const QString &szMaterial );
	void Rebuild();
	void Check();
	// The material the 3D preview's ground is drawn in.
	void SetGround( const QString &szMaterial );
	// The right side: the sprite sheet (false) or the 3D preview (true).
	void ShowPreview( bool b3d );
	[[nodiscard]] CDetailPreview *GetPreview() const { return m_pPreview; }
signals:
	void RefreshRequested();
	void OpenTextureRequested( const QString &szPath );
	void OpenModelRequested( const QString &szPath );
	void PackedTexture( const QString &szMaterial, const std::vector<std::byte> &bytes );

private:
	QWidget *BuildCard( const vt::detail::NodePath_t &path );
	void AddType();
	void AddBlock( const vt::detail::NodePath_t &parent, bool bModel );
	void RemoveNode( const vt::detail::NodePath_t &path );
	void RenameNode( const vt::detail::NodePath_t &path );
	void ShowCardMenu( const vt::detail::NodePath_t &path, const QPoint &globalAt );
	void ShowTypesMenu( const QPoint &at );
	void ShowFieldMenu( const vt::detail::NodePath_t &field, const QPoint &globalAt );
	// Where a block of nDepth (0: a field) goes when put at target; nullopt where it can't.
	struct Placement_t
	{
		vt::detail::NodePath_t m_Parent;
		std::size_t m_nIndex = 0;
		bool m_bInto = false;
	};
	[[nodiscard]] std::optional<Placement_t> PlaceAt( std::size_t nDepth, const vt::detail::NodePath_t &target, bool bAfter ) const;
	// Whether the block at from can go there: not into itself, and somewhere else than where it is.
	[[nodiscard]] static bool CanMove( const vt::detail::NodePath_t &from, const Placement_t &place );
	// The selection shown on the cards, sheet and preview, without making the cards again.
	void ApplySelection();
	void LoadSheet();
	[[nodiscard]] QString SpriteMaterialKey() const;
	void RememberSpriteMaterial();
	void RestoreSpriteMaterial();
	void ChoosePictures();
	void UpdateSheetRects();
	void QueueRebuild();
	[[nodiscard]] QWidget *EntryPicture( const vt::detail::NodePath_t &path );
	// The "sprite" and "spritesize" values that put an entry's picture at rect on the sheet.
	[[nodiscard]] std::optional<std::pair<std::string, std::string>> SpriteValues( const vt::kv1::CNode &node, const QRectF &rect ) const;
	void FillGrounds();

	CDetailDocument *m_pDocument;
	vt::detail::CSchema m_Schema;
	vt::material::Reader_t m_pfnRead;
	vt::detail::LintContext_t m_Context;
	std::vector<vt::detail::Issue_t> m_Issues;
	vt::detail::NodePath_t m_Selected;
	QListWidget *m_pTypes;
	QScrollArea *m_pCards;
	QTreeWidget *m_pMessages;
	QLineEdit *m_pMaterial;
	QLabel *m_pIssueCount = nullptr; // how many messages, in the toolbar
	CDetailSheet *m_pSheet;
	QAction *m_pDuplicate = nullptr;
	QToolButton *m_pDuplicateButton = nullptr;
	CDetailPreview *m_pPreview = nullptr;
	QStackedWidget *m_pRight = nullptr;
	QToolButton *m_pSheetButton = nullptr;
	QToolButton *m_p3dButton = nullptr;
	QComboBox *m_pGround = nullptr;
	QLabel *m_pGroundPicture = nullptr;
	QString m_szGroundType;          // the type the ground list was made for
	bool m_bGroundChosen = false;    // picked by hand, so a new type doesn't change it
	QString m_szTexturePath;
	// The file the remembered sprite material is kept under, once restored for it.
	QString m_szMaterialFor;
	std::map<QString, QImage> m_PackedImages;
	bool m_bQueued = false;
	bool m_bFilling = false;
};
