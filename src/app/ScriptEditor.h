//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Scripts in a tab of their own: VScript (Squirrel), Lua, SourcePawn and console
//          configs, coloured by language, found in and saved like any text.
//
//===========================================================================//
#pragma once

#include <QString>
#include <QWidget>

#include "EditorTab.h"

class CCodeEdit;
class QLabel;

enum class ScriptLanguage_t
{
	SCRIPT_LANGUAGE_SQUIRREL,   // .nut: VScript
	SCRIPT_LANGUAGE_LUA,        // .lua: Garry's Mod
	SCRIPT_LANGUAGE_SOURCEPAWN, // .sp, .inc: SourceMod plugins
	SCRIPT_LANGUAGE_CONFIG,     // .cfg: console commands
};

class CScriptEditor : public QWidget, public IEditorTab
{
	Q_OBJECT

public:
	// szFile: a file on disk, a game path when bFromGame, or a bare name ("script.nut") for a new
	// script that is saved somewhere the first time.
	CScriptEditor( const QString &szFile, bool bFromGame, const QString &szText, QWidget *pParent = nullptr );

	// Whether a file is a script, by its extension. Stripper configs are .cfg too: they are told
	// apart before this is asked.
	[[nodiscard]] static bool IsScriptFile( const QString &szPath );
	[[nodiscard]] static ScriptLanguage_t LanguageFor( const QString &szPath );
	[[nodiscard]] static QString LanguageName( ScriptLanguage_t nLanguage );
	// A read-only box of a script's text, coloured by its language (the previews').
	[[nodiscard]] static CCodeEdit *MakeView( const QString &szPath, const QString &szText );

	[[nodiscard]] const QString &GetFile() const { return m_szFile; }
	[[nodiscard]] bool IsUntitled() const { return m_bUntitled; }
	[[nodiscard]] bool IsModified() const;
	[[nodiscard]] CCodeEdit *GetEdit() const { return m_pEdit; }

	[[nodiscard]] QString GetTabTitle() const override;
	[[nodiscard]] QString GetSessionEntry() const override;
	[[nodiscard]] bool IsFromGame() const override { return m_bFromGame; }
	bool ConfirmClose() override;
	bool Save() override;
	bool SaveAs() override;

signals:
	// The title changed: changes made or saved, or saved under another name.
	void TitleChanged();

private:
	bool SaveTo( const QString &szPath );
	void SetLanguage( ScriptLanguage_t nLanguage );
	void UpdateStatus();

	QString m_szFile;
	bool m_bFromGame = false;
	bool m_bUntitled = false;
	bool m_bCrLf = false; // the file's lines ended in CR LF, and are saved so
	ScriptLanguage_t m_nLanguage = ScriptLanguage_t::SCRIPT_LANGUAGE_SQUIRREL;
	CCodeEdit *m_pEdit = nullptr;
	QLabel *m_pStatus = nullptr;
	class CScriptHighlighter *m_pHighlighter = nullptr;
};
