//===========================================================================//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Purpose: Scripts in a tab of their own: VScript (Squirrel), Lua, SourcePawn and console
//          configs, coloured by language, found in and saved like any text.
//
//===========================================================================//
#include "ScriptEditor.h"

#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QSaveFile>
#include <QSet>
#include <QTextBlock>
#include <QVBoxLayout>

#include "CodeEdit.h"
#include "FileDialogs.h"

namespace
{

// Block states: inside a comment that goes on past the line, or a Lua long string.
enum
{
	STATE_NONE = 0,
	STATE_COMMENT = 1,
	STATE_LONG_STRING = 2,
};

//-----------------------------------------------------------------------------
// Purpose: A language's words, and the names its scripts call most (the game's functions).
//-----------------------------------------------------------------------------
const QSet<QString> &KeywordsFor( ScriptLanguage_t nLanguage )
{
	static const QSet<QString> s_Squirrel{ "base", "break", "case", "catch", "class", "clone", "const", "constructor", "continue", "default", "delete", "else", "enum", "extends", "for", "foreach", "function", "if", "in", "instanceof", "local", "null", "resume", "return", "static", "switch", "this", "throw", "try", "typeof", "while", "yield", "true", "false" };
	static const QSet<QString> s_Lua{ "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while" };
	static const QSet<QString> s_SourcePawn{ "any", "bool", "break", "case", "char", "const", "continue", "decl", "default", "delete", "do", "else", "enum", "false", "float", "for", "forward", "function", "if", "int", "methodmap", "native", "new", "null", "property", "public", "return", "sizeof", "static", "stock", "struct", "switch", "this", "true", "typedef", "typeset", "view_as", "void", "while" };
	static const QSet<QString> s_None;
	switch ( nLanguage )
	{
		case ScriptLanguage_t::SCRIPT_LANGUAGE_SQUIRREL: return s_Squirrel;
		case ScriptLanguage_t::SCRIPT_LANGUAGE_LUA: return s_Lua;
		case ScriptLanguage_t::SCRIPT_LANGUAGE_SOURCEPAWN: return s_SourcePawn;
		case ScriptLanguage_t::SCRIPT_LANGUAGE_CONFIG: return s_None;
	}
	return s_None;
}

const QSet<QString> &BuiltinsFor( ScriptLanguage_t nLanguage )
{
	static const QSet<QString> s_Squirrel{ "print", "printl", "self", "activator", "caller", "Entities", "EntFire", "EntFireByHandle", "DoEntFire", "DoIncludeScript", "IncludeScript", "Time", "FrameTime", "RandomInt", "RandomFloat", "Vector", "QAngle", "Assert", "SpawnEntityFromTable", "CreateProp", "ScriptPrintMessageChatAll", "ScriptPrintMessageCenterAll", "SendToConsole", "SendToServerConsole", "Convars" };
	static const QSet<QString> s_Lua{ "print", "pairs", "ipairs", "type", "tostring", "tonumber", "require", "include", "AddCSLuaFile", "hook", "net", "util", "ents", "player", "timer", "game", "Vector", "Angle", "Entity", "LocalPlayer", "IsValid", "SERVER", "CLIENT", "self" };
	static const QSet<QString> s_SourcePawn{ "OnPluginStart", "OnPluginEnd", "OnMapStart", "OnMapEnd", "OnClientPutInServer", "OnClientDisconnect", "PrintToChat", "PrintToChatAll", "PrintToServer", "PrintToConsole", "ReplyToCommand", "RegConsoleCmd", "RegAdminCmd", "HookEvent", "CreateConVar", "CreateTimer", "FindEntityByClassname", "AcceptEntityInput", "GetClientName", "IsClientInGame", "Plugin", "myinfo", "Handle", "ConVar", "Event", "Action", "Plugin_Continue", "Plugin_Handled", "Plugin_Stop" };
	static const QSet<QString> s_None;
	switch ( nLanguage )
	{
		case ScriptLanguage_t::SCRIPT_LANGUAGE_SQUIRREL: return s_Squirrel;
		case ScriptLanguage_t::SCRIPT_LANGUAGE_LUA: return s_Lua;
		case ScriptLanguage_t::SCRIPT_LANGUAGE_SOURCEPAWN: return s_SourcePawn;
		case ScriptLanguage_t::SCRIPT_LANGUAGE_CONFIG: return s_None;
	}
	return s_None;
}

} // namespace

// Comments, strings, numbers, the language's words and the game's names, braces. Console configs
// have no words of their own: each command's first word is coloured instead.
class CScriptHighlighter : public CCodeHighlighter
{
public:
	CScriptHighlighter( CCodeEdit *pEdit, ScriptLanguage_t nLanguage )
		: CCodeHighlighter( pEdit ),
		  m_nLanguage( nLanguage )
	{
	}

	void SetLanguage( ScriptLanguage_t nLanguage )
	{
		m_nLanguage = nLanguage;
		rehighlight();
	}

protected:
	void highlightBlock( const QString &szText ) override
	{
		const CodeColors_t &colors = Colors();
		const QTextCharFormat keyword = Format( colors.m_Keyword, true );
		const QTextCharFormat builtin = Format( colors.m_Key );
		const QTextCharFormat string = Format( colors.m_String );
		const QTextCharFormat number = Format( colors.m_Number );
		const QTextCharFormat comment = Format( colors.m_Comment, false, true );
		const QTextCharFormat special = Format( colors.m_Special );
		const QTextCharFormat brace = Format( colors.m_Brace, true );
		const bool bLua = m_nLanguage == ScriptLanguage_t::SCRIPT_LANGUAGE_LUA;
		const bool bConfig = m_nLanguage == ScriptLanguage_t::SCRIPT_LANGUAGE_CONFIG;
		const QString szCommentEnd = bLua ? QStringLiteral( "]]" ) : QStringLiteral( "*/" );
		const QSet<QString> &keywords = KeywordsFor( m_nLanguage );
		const QSet<QString> &builtins = BuiltinsFor( m_nLanguage );
		const auto n = static_cast<int>( szText.size() );
		const auto at = [ & ]( int i, QStringView sz ) { return QStringView( szText ).mid( i ).startsWith( sz ); };
		setCurrentBlockState( STATE_NONE );

		int i = 0;
		// What goes on from the line before: a comment, or a Lua long string, to its end.
		if ( previousBlockState() == STATE_COMMENT || previousBlockState() == STATE_LONG_STRING )
		{
			const bool bComment = previousBlockState() == STATE_COMMENT;
			const qsizetype nEnd = szText.indexOf( bComment ? szCommentEnd : QStringLiteral( "]]" ) );
			if ( nEnd < 0 )
			{
				setFormat( 0, n, bComment ? comment : string );
				setCurrentBlockState( previousBlockState() );
				return;
			}
			i = static_cast<int>( nEnd ) + 2;
			setFormat( 0, i, bComment ? comment : string );
		}

		// SourcePawn's preprocessor lines (#include, #define, #pragma) are one colour.
		if ( m_nLanguage == ScriptLanguage_t::SCRIPT_LANGUAGE_SOURCEPAWN && szText.trimmed().startsWith( u'#' ) )
		{
			setFormat( 0, n, special );
			return;
		}

		bool bCommandStart = true; // a config's next word starts a command
		while ( i < n )
		{
			const QChar c = szText[ i ];
			if ( c.isSpace() )
			{
				i++;
				continue;
			}
			// Comments: to the line's end, or past it until they close.
			const bool bBlock = bLua ? at( i, u"--[[" ) : !bConfig && at( i, u"/*" );
			if ( bBlock )
			{
				const qsizetype nEnd = szText.indexOf( szCommentEnd, i + ( bLua ? 4 : 2 ) );
				if ( nEnd < 0 )
				{
					setFormat( i, n - i, comment );
					setCurrentBlockState( STATE_COMMENT );
					return;
				}
				setFormat( i, static_cast<int>( nEnd ) + 2 - i, comment );
				i = static_cast<int>( nEnd ) + 2;
				continue;
			}
			if ( bLua ? at( i, u"--" ) : at( i, u"//" ) || ( m_nLanguage == ScriptLanguage_t::SCRIPT_LANGUAGE_SQUIRREL && c == u'#' ) )
			{
				setFormat( i, n - i, comment );
				return;
			}
			if ( bLua && at( i, u"[[" ) )
			{
				const qsizetype nEnd = szText.indexOf( QStringLiteral( "]]" ), i + 2 );
				if ( nEnd < 0 )
				{
					setFormat( i, n - i, string );
					setCurrentBlockState( STATE_LONG_STRING );
					return;
				}
				setFormat( i, static_cast<int>( nEnd ) + 2 - i, string );
				i = static_cast<int>( nEnd ) + 2;
				continue;
			}
			if ( c == u'"' || ( c == u'\'' && !bConfig ) )
			{
				int j = i + 1;
				while ( j < n && szText[ j ] != c )
					j += szText[ j ] == u'\\' && !bConfig ? 2 : 1;
				const int nStop = std::min( n, j + 1 );
				setFormat( i, nStop - i, string );
				i = nStop;
				bCommandStart = false;
				continue;
			}
			if ( c.isDigit() || ( c == u'.' && i + 1 < n && szText[ i + 1 ].isDigit() ) )
			{
				int j = i + 1;
				while ( j < n && ( szText[ j ].isLetterOrNumber() || szText[ j ] == u'.' ) )
					j++;
				setFormat( i, j - i, number );
				i = j;
				bCommandStart = false;
				continue;
			}
			if ( c.isLetter() || c == u'_' || ( bConfig && ( c == u'+' || c == u'-' ) ) )
			{
				int j = i + 1;
				while ( j < n && ( szText[ j ].isLetterOrNumber() || szText[ j ] == u'_' || ( bConfig && szText[ j ] == u'.' ) ) )
					j++;
				const QString szWord = szText.mid( i, j - i );
				if ( bConfig ? bCommandStart : keywords.contains( szWord ) )
					setFormat( i, j - i, keyword );
				else if ( builtins.contains( szWord ) )
					setFormat( i, j - i, builtin );
				i = j;
				bCommandStart = false;
				continue;
			}
			if ( QStringView( u"{}()[]" ).contains( c ) )
				setFormat( i, 1, brace );
			else if ( bConfig && c == u';' )
				bCommandStart = true;
			i++;
		}
	}

private:
	ScriptLanguage_t m_nLanguage;
};

//-----------------------------------------------------------------------------
// Purpose: The text as read, its line endings noted so they are written back the same.
//-----------------------------------------------------------------------------
CScriptEditor::CScriptEditor( const QString &szFile, bool bFromGame, const QString &szText, QWidget *pParent )
	: QWidget( pParent ),
	  m_szFile( szFile ),
	  m_bFromGame( bFromGame ),
	  m_bUntitled( !bFromGame && !QFileInfo( szFile ).isAbsolute() ),
	  m_bCrLf( szText.contains( QStringLiteral( "\r\n" ) ) ),
	  m_nLanguage( LanguageFor( szFile ) )
{
	setObjectName( QStringLiteral( "scriptEditor" ) );
	auto *pLayout = new QVBoxLayout( this );
	pLayout->setContentsMargins( 0, 0, 0, 0 );
	pLayout->setSpacing( 2 );
	m_pEdit = new CCodeEdit;
	m_pEdit->setObjectName( QStringLiteral( "scriptText" ) );
	m_pEdit->setLineWrapMode( QPlainTextEdit::NoWrap );
	m_pEdit->setPlainText( QString( szText ).replace( QStringLiteral( "\r\n" ), QStringLiteral( "\n" ) ) );
	m_pEdit->document()->setModified( false );
	m_pHighlighter = new CScriptHighlighter( m_pEdit, m_nLanguage );
	m_pStatus = new QLabel;
	m_pStatus->setObjectName( QStringLiteral( "scriptStatus" ) );
	m_pStatus->setContentsMargins( 6, 0, 6, 2 );
	pLayout->addWidget( m_pEdit, 1 );
	pLayout->addWidget( m_pStatus );
	connect( m_pEdit->document(), &QTextDocument::modificationChanged, this, &CScriptEditor::TitleChanged );
	connect( m_pEdit, &QPlainTextEdit::cursorPositionChanged, this, &CScriptEditor::UpdateStatus );
	UpdateStatus();
}

//-----------------------------------------------------------------------------
// Purpose: By extension; a .cfg's being Stripper's is told apart before.
//-----------------------------------------------------------------------------
bool CScriptEditor::IsScriptFile( const QString &szPath )
{
	const QString szSuffix = QFileInfo( szPath ).suffix().toLower();
	return szSuffix == u"nut" || szSuffix == u"lua" || szSuffix == u"sp" || szSuffix == u"inc" || szSuffix == u"cfg";
}

//-----------------------------------------------------------------------------
// Purpose: The code box the editor uses, read-only, with its colours (and Ctrl+F's find bar).
//-----------------------------------------------------------------------------
CCodeEdit *CScriptEditor::MakeView( const QString &szPath, const QString &szText )
{
	auto *pEdit = new CCodeEdit;
	pEdit->setLineWrapMode( QPlainTextEdit::NoWrap );
	pEdit->setPlainText( szText );
	pEdit->setReadOnly( true );
	pEdit->setAcceptDrops( false ); // dropped files go to the main window, which opens them
	new CScriptHighlighter( pEdit, LanguageFor( szPath ) );
	return pEdit;
}

//-----------------------------------------------------------------------------
// Purpose: By extension; anything else is taken for VScript, the scripts maps run.
//-----------------------------------------------------------------------------
ScriptLanguage_t CScriptEditor::LanguageFor( const QString &szPath )
{
	const QString szSuffix = QFileInfo( szPath ).suffix().toLower();
	if ( szSuffix == u"lua" )
		return ScriptLanguage_t::SCRIPT_LANGUAGE_LUA;
	if ( szSuffix == u"sp" || szSuffix == u"inc" )
		return ScriptLanguage_t::SCRIPT_LANGUAGE_SOURCEPAWN;
	if ( szSuffix == u"cfg" )
		return ScriptLanguage_t::SCRIPT_LANGUAGE_CONFIG;
	return ScriptLanguage_t::SCRIPT_LANGUAGE_SQUIRREL;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
QString CScriptEditor::LanguageName( ScriptLanguage_t nLanguage )
{
	switch ( nLanguage )
	{
		case ScriptLanguage_t::SCRIPT_LANGUAGE_SQUIRREL: return tr( "VScript (Squirrel)" );
		case ScriptLanguage_t::SCRIPT_LANGUAGE_LUA: return tr( "Lua" );
		case ScriptLanguage_t::SCRIPT_LANGUAGE_SOURCEPAWN: return tr( "SourcePawn" );
		case ScriptLanguage_t::SCRIPT_LANGUAGE_CONFIG: return tr( "Console config" );
	}
	return {};
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
bool CScriptEditor::IsModified() const
{
	return m_pEdit->document()->isModified();
}

//-----------------------------------------------------------------------------
// Purpose: The file's name, starred while it has unsaved changes.
//-----------------------------------------------------------------------------
QString CScriptEditor::GetTabTitle() const
{
	return ( IsModified() ? QStringLiteral( "*" ) : QString{} ) + QFileInfo( m_szFile ).fileName();
}

//-----------------------------------------------------------------------------
// Purpose: A new script that was never saved isn't reopened.
//-----------------------------------------------------------------------------
QString CScriptEditor::GetSessionEntry() const
{
	if ( m_bUntitled )
		return {};
	return QStringLiteral( "script\t%1\t%2" ).arg( m_bFromGame ? QStringLiteral( "game" ) : QStringLiteral( "disk" ), m_szFile );
}

//-----------------------------------------------------------------------------
// Purpose: Save, drop the changes, or keep the tab.
//-----------------------------------------------------------------------------
bool CScriptEditor::ConfirmClose()
{
	if ( !IsModified() )
		return true;
	const auto nAnswer = QMessageBox::question( this, tr( "Unsaved Script" ), tr( "Save the changes to %1?" ).arg( QFileInfo( m_szFile ).fileName() ), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel );
	if ( nAnswer == QMessageBox::Save )
		return Save();
	return nAnswer == QMessageBox::Discard;
}

//-----------------------------------------------------------------------------
// Purpose: In place; a new script, or one read from the game's archives, asks where.
//-----------------------------------------------------------------------------
bool CScriptEditor::Save()
{
	if ( m_bUntitled || m_bFromGame )
		return SaveAs();
	return SaveTo( m_szFile );
}

//-----------------------------------------------------------------------------
// Purpose: Saved elsewhere, the tab goes on with that file (and its language, by extension).
//-----------------------------------------------------------------------------
bool CScriptEditor::SaveAs()
{
	const QString szFilters = tr( "Scripts (*.nut *.lua *.sp *.inc *.cfg);;All files (*)" );
	const QString szPath = AskSaveFile( this, tr( "Save Script" ), QFileInfo( m_szFile ).fileName(), szFilters );
	if ( szPath.isEmpty() || !SaveTo( szPath ) )
		return false;
	m_szFile = QFileInfo( szPath ).absoluteFilePath();
	m_bFromGame = false;
	m_bUntitled = false;
	SetLanguage( LanguageFor( m_szFile ) );
	emit TitleChanged();
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: Writes the text out whole, or leaves the file as it was and says why.
//-----------------------------------------------------------------------------
bool CScriptEditor::SaveTo( const QString &szPath )
{
	QString szText = m_pEdit->toPlainText();
	if ( m_bCrLf )
		szText.replace( u'\n', QStringLiteral( "\r\n" ) );
	const QByteArray bytes = szText.toUtf8();
	QSaveFile file( szPath );
	if ( !file.open( QIODevice::WriteOnly ) || file.write( bytes ) != bytes.size() || !file.commit() )
	{
		QMessageBox::warning( this, tr( "Save Script" ), tr( "Couldn't write %1: %2" ).arg( QDir::toNativeSeparators( szPath ), file.errorString() ) );
		return false;
	}
	m_pEdit->document()->setModified( false );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CScriptEditor::SetLanguage( ScriptLanguage_t nLanguage )
{
	if ( nLanguage == m_nLanguage )
		return;
	m_nLanguage = nLanguage;
	m_pHighlighter->SetLanguage( nLanguage );
	UpdateStatus();
}

//-----------------------------------------------------------------------------
// Purpose: The language and where the cursor is.
//-----------------------------------------------------------------------------
void CScriptEditor::UpdateStatus()
{
	const QTextCursor cursor = m_pEdit->textCursor();
	m_pStatus->setText( tr( "%1 · Ln %2, Col %3" ).arg( LanguageName( m_nLanguage ) ).arg( cursor.blockNumber() + 1 ).arg( cursor.positionInBlock() + 1 ) );
}
