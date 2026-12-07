//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Hammer's Object Properties, for the selected entities: Class Info (the keys, with
//          SmartEdit's names and typed editors, or the raw keys to add and change), Outputs
//          (to add, change and delete; as a list, or as text by a preference) and Inputs
//          (what fires at the selection), with Mark to go to the other end, then Flags.
//          Every change is one step to undo.
//
//===========================================================================//
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QSet>
#include <QStringList>
#include <QStyledItemDelegate>
#include <QWidget>

#include "map/Edit.h"
#include "map/MapDocument.h"
#include "map/Properties.h"

class CMapProperties;

// What a key's value names that has an editor of its own: Object Properties opens it there.
enum class MapAsset_t : int
{
	MAP_ASSET_NONE,
	MAP_ASSET_MODEL,      // studio keys: "models/x.mdl"
	MAP_ASSET_PARTICLE,   // particlesystem keys: a system's name
	MAP_ASSET_SOUND,      // sound keys naming a soundscript entry
	MAP_ASSET_SOUNDSCAPE, // env_soundscape's soundscape
	MAP_ASSET_SKY,        // worldspawn's skyname
	MAP_ASSET_DETAIL,     // worldspawn's detailvbsp
	MAP_ASSET_MATERIAL,   // material, decal and sprite keys, worldspawn's detailmaterial
	MAP_ASSET_SCRIPT,     // vscripts: the first script, under scripts/vscripts/
};
class CMapModelProperties;
class CCodeEdit;
class QStackedWidget;
class QDialog;
class QAction;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;
class QTextBrowser;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

// Edits a key's value by its type (a choices key as a combo of its names), and an output's
// columns; what is typed goes to the panel, not to the item.
class CPropertyDelegate : public QStyledItemDelegate
{
	Q_OBJECT

public:
	CPropertyDelegate( CMapProperties &panel, QTreeWidget &list );

	QWidget *createEditor( QWidget *pParent, const QStyleOptionViewItem &option, const QModelIndex &index ) const override;
	void setEditorData( QWidget *pEditor, const QModelIndex &index ) const override;
	void setModelData( QWidget *pEditor, QAbstractItemModel *pModel, const QModelIndex &index ) const override;
	// Each cell boxed, as a spreadsheet's are, so long rows stay apart.
	void paint( QPainter *pPainter, const QStyleOptionViewItem &option, const QModelIndex &index ) const override;

protected:
	// Tab completes in a cell with suggestions before it moves on.
	bool eventFilter( QObject *pObject, QEvent *pEvent ) override;

private:
	CMapProperties &m_Panel;
	QTreeWidget &m_List;
};

class CMapProperties : public QWidget
{
	Q_OBJECT

public:
	explicit CMapProperties( CMapDocument &document, QWidget *pParent = nullptr );

	// Shows the document's selection as it is now.
	void Refresh();
	// Shows the world instead (Hammer's Map Properties): its keys and outputs, no inputs.
	void SetWorld( bool bWorld );
	[[nodiscard]] bool IsWorld() const { return m_bWorld; }
	[[nodiscard]] bool IsSmartEdit() const;
	[[nodiscard]] QTreeWidgetItem *OutputItem( std::size_t nRow ) const;
	void SetSmartEdit( bool bSmartEdit );
	// Puts the keyboard in the keys list (Alt+Enter).
	void FocusKeys();
	void SetFacePickKey( const QString &szKey );
	void BrowseInstanceFile();
	[[nodiscard]] const vt::map::PropertySheet_t &GetSheet() const { return m_Sheet; }
	[[nodiscard]] QTreeWidget *GetKeys() const { return m_pKeys; }
	// A sheet row's item in the keys list (under its group's header with SmartEdit), or nullptr.
	[[nodiscard]] QTreeWidgetItem *GetKeyItem( std::size_t nRow ) const;
	// The entity reference (the Help button): the class, its keys and their values, its flags,
	// inputs and outputs, as the game data describes them. Opened, it follows the selection.
	void ShowReference();
	[[nodiscard]] QDialog *GetReferenceWindow() const { return m_pReference; }
	// That reference as a page (HTML), for a class of the game data.
	[[nodiscard]] static QString ReferenceHtml( const vt::map::FgdClass_t &fgdClass );
	[[nodiscard]] QTreeWidget *GetOutputs() const { return m_pOutputs; }
	// The outputs as text (the preference's other view), and putting what it says in.
	[[nodiscard]] CCodeEdit *GetOutputText() const { return m_pOutputText; }
	bool ApplyOutputText();
	// What the text says, or why it can't be read: its problems by line.
	[[nodiscard]] static std::optional<std::vector<vt::map::PropertyConnection_t>> ParseOutputText( const QString &szText, std::vector<std::pair<int, QString>> *pProblems, std::vector<int> *pLines = nullptr );
	[[nodiscard]] static QString OutputText( const std::vector<vt::map::PropertyConnection_t> &outputs );
	// The names an output may target: the map's named entities, then the special ones.
	[[nodiscard]] QStringList GetTargetNames() const;
	[[nodiscard]] CMapModelProperties &GetModelProperties() const { return *m_pModel; }

	// The edits the lists make (and tests): a key's value on every selected entity, a key
	// renamed (SmartEdit off), the selected entities' class, an output's column, the comments.
	void CommitKey( std::size_t nRow, const std::string &szValue );
	void RenameKey( std::size_t nRow, const std::string &szKey );
	void CommitClass( const std::string &szClass );
	void CommitOutput( std::size_t nRow, int nColumn, const std::string &szValue );
	void CommitComments();
	void AddKey();
	void RemoveKey();
	void AddOutput();
	void RemoveOutput();
	// Class Info's Copy and Paste: the keys of the one selected entity to the clipboard, one
	// "key" "value" a line, and those lines' keys set on every selected entity (its class and
	// origin aside) as one step to undo.
	int CopyKeys();
	bool PasteKeys();
	// The VisGroup tab: the selection put in the visgroup with that id, or taken out of it;
	// a new visgroup holding it.
	void SetInVisgroup( int nId, bool bIn );
	void AddToNewVisgroup( const QString &szName );
	// The Info tab: what the selection is and where, as rows of a name and a value under
	// headings; Copy puts the rows picked (else all) on the clipboard, a "name: value" a line.
	// Returns how many lines it copied.
	int CopyInfo( bool bAll = false );
	// The selected outputs (several, with Ctrl or Shift): to the clipboard as the text view
	// writes them, out of their entities, copied in after themselves, or what the clipboard
	// holds added to every selected entity. Each is one step to undo.
	int CopyOutputs();
	void CutOutputs();
	void DeleteOutputs();
	void DuplicateOutputs();
	bool PasteOutputs();
	// A key's row's right-click menu (nullopt: below the rows), and what it uses.
	void ShowKeyMenu( std::optional<std::size_t> nRow, const QPoint &globalAt );
	void RemoveKeyAt( std::optional<std::size_t> nRow );
	// The FGD's default for a row's key, for the selection's class; nullopt when it has none.
	[[nodiscard]] std::optional<std::string> GetKeyDefault( std::size_t nRow ) const;
	// What an editor for a key or an output's column may choose from (value and name), if it
	// is a choice; the first is empty for a free field.
	[[nodiscard]] std::vector<std::pair<std::string, std::string>> GetKeyChoices( std::size_t nRow ) const;
	[[nodiscard]] std::vector<std::pair<std::string, std::string>> GetOutputChoices( std::size_t nRow, int nColumn ) const;

	void PreviewSides( std::size_t nRow, const QString &szValue );

	// What Browse picks from: the names of a key type ("sound", "particlesystem", "studio",
	// "sprite"), and the texture browser for materials and decals (the name picked, if one was).
	void SetNameSource( std::function<QStringList( const std::string &szType )> pfnNames ) { m_pfnNames = std::move( pfnNames ); }
	// Browse for material, decal, sprite and model keys: the texture or model browser, given
	// the key's type.
	void SetPicker( std::function<std::optional<QString>( const std::string &szType, const QString &szCurrent )> pfnPick ) { m_pfnPick = std::move( pfnPick ); }
	using SoundPreview_t = std::function<void( const QString &, std::optional<double>, std::optional<double> )>;
	void SetSoundPreview( SoundPreview_t pfnPlay, std::function<void()> pfnStop );
	void SetSoundPlaying( bool bPlaying );
	void BrowseKey( std::size_t nRow );
	[[nodiscard]] static bool IsBrowsable( const std::string &szType );
	// What a row's value names that opens in an editor, and that editor's button text.
	[[nodiscard]] MapAsset_t AssetOf( const vt::map::PropertyRow_t &row ) const;
	[[nodiscard]] static QString OpenText( MapAsset_t nAsset );
	// Open in its editor, for keys AssetOf names: the asset and the key's value.
	void SetOpener( std::function<void( MapAsset_t nAsset, const QString &szValue )> pfnOpen ) { m_pfnOpen = std::move( pfnOpen ); }
	void OpenKey( std::size_t nRow );

signals:
	void FacesHighlighted( const QString &szKey, const QString &szValue );
	void FacePickRequested( const QString &szKey );

protected:
	bool eventFilter( QObject *pWatched, QEvent *pEvent ) override;

private:
	void ShowHelp();
	void ApplyColumnFit();
	void ApplyOutputView();
	void FillOutputText();
	void CheckOutputText();
	[[nodiscard]] std::optional<std::uint32_t> OutputOwner() const;
	[[nodiscard]] std::vector<std::uint32_t> OutputOwners() const;
	[[nodiscard]] std::vector<std::size_t> SelectedOutputRows() const;
	void SetOutputs( const QString &szUndo, const std::map<std::uint32_t, std::vector<vt::map::PropertyConnection_t>> &outputs );
	void ShowOutputMenu( const QPoint &globalAt );
	[[nodiscard]] QStringList InputsFor( const std::string &szTarget ) const;
	[[nodiscard]] bool IsSoundKey( const vt::map::PropertyRow_t &row ) const;
	void PreviewSound( const QString &szName );
	void Mark( const QTreeWidget *pList );
	void FlagChanged( QTreeWidgetItem *pItem );
	void RefreshVisgroups();
	void RefreshInfo();
	void ShowAddToVisgroupMenu();
	// An edit of the selected entities, made after the list that asked for it is done with
	// its editor; szName is its name in Edit > Undo.
	void Apply( const QString &szName, std::function<vt::map::MapEdit_t( const vt::map::CScene & )> pfnEdit );
	// The outputs of one selected entity as the list has them now.
	[[nodiscard]] std::vector<vt::map::Connection_t> OutputsOf( std::uint32_t nObject ) const;
	[[nodiscard]] vt::map::MapEdit_t EditShown( const vt::map::CScene &scene, const std::vector<std::uint32_t> &selection, const std::function<void( vt::map::Entity_t & )> &pfnEdit ) const;
	[[nodiscard]] bool TargetExists( const std::string &szTarget ) const;

	CMapDocument &m_Document;
	vt::map::PropertySheet_t m_Sheet;
	bool m_bFilling = false; // Refresh is putting rows in: their signals aren't edits
	bool m_bWorld = false;
	// The game data the class field's completer lists: it is built again only when that changes.
	std::weak_ptr<const vt::map::CFgd> m_pCompleterFgd;
	bool m_bCompleterBuilt = false;
	QLineEdit *m_pClass = nullptr;
	QToolButton *m_pSmartEdit = nullptr;
	QToolButton *m_pReferenceButton = nullptr;
	QToolButton *m_pFitColumns = nullptr;
	QDialog *m_pReference = nullptr;
	QTextBrowser *m_pReferenceText = nullptr;
	QSet<QString> m_FoldedGroups; // the keys' groups folded away, by name: kept across selections
	void RefreshReference();
	QTabWidget *m_pTabs = nullptr;
	CMapModelProperties *m_pModel = nullptr;
	QTreeWidget *m_pKeys = nullptr;
	QTreeWidget *m_pVisgroups = nullptr;
	QWidget *m_pVisgroupsPage = nullptr;
	QPushButton *m_pAddToVisgroup = nullptr;
	QTreeWidget *m_pInfo = nullptr;
	QWidget *m_pInfoPage = nullptr;
	QToolButton *m_pKeysButton = nullptr;
	QAction *m_pCopyKeys = nullptr;
	QAction *m_pPasteKeys = nullptr;
	QPushButton *m_pBrowseInstance = nullptr;
	QPushButton *m_pPickFaces = nullptr;
	QPushButton *m_pBrowseKey = nullptr;
	QPushButton *m_pPlaySound = nullptr;
	QPushButton *m_pOpenKey = nullptr;
	std::function<void( MapAsset_t, const QString & )> m_pfnOpen;
	SoundPreview_t m_pfnPlaySound;
	std::function<void()> m_pfnStopSound;
	bool m_bSoundPlaying = false;
	std::function<QStringList( const std::string &szType )> m_pfnNames;
	std::function<std::optional<QString>( const std::string &szType, const QString &szCurrent )> m_pfnPick;
	QString m_szFacePickKey;
	QPushButton *m_pAddKey = nullptr;
	QPushButton *m_pRemoveKey = nullptr;
	QLabel *m_pHelp = nullptr;
	QLabel *m_pMissingSides = nullptr;
	QPlainTextEdit *m_pComments = nullptr;
	QTreeWidget *m_pFlags = nullptr;
	QTreeWidget *m_pOutputs = nullptr;
	QStackedWidget *m_pOutputPages = nullptr; // the list, or the text
	QToolButton *m_pOutputsAsText = nullptr;
	QToolButton *m_pOutputsWrap = nullptr; // the text's word wrap, shown with the text
	CCodeEdit *m_pOutputText = nullptr;
	QPushButton *m_pApplyText = nullptr;
	QLabel *m_pTextNote = nullptr;
	QTreeWidget *m_pInputs = nullptr;
};
