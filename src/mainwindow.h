// The window around the page: menus, toolbar, find bar, files.
#pragma once

#include "recall.h"
#include <QElapsedTimer>

#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QSettings>
#include <QTimer>

class QAction;
class QComboBox;
class QDockWidget;
class QLabel;
class QLineEdit;
class QLocalServer;
class QMenu;
class QProcess;
class QPushButton;
class QTreeWidget;
class QTextBrowser;

namespace jot {

class ClaudePanel;
class Editor;
class Storyboard;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;
    void open(const QString &path);     // a file that does not exist yet becomes a new document with that name
    void goToLine(int line);            // of the file that is open, if it is code (jotter file --line 212)
    // What a learned folder has more than once, as a document to read (see Recall::copies).
    QString copiesReport(const QString &folder);
    // Whether windows keep the learned folders as they are now, by themselves (the tests do not: they say when).
    static bool keepsFresh;
    void freshen();                     // read again what has changed in them, behind the window's back
    bool offerRecovery();               // after a crash: bring back the unsaved, untitled documents (false: there were none)
    void welcome(bool always);          // the welcome tour (data/welcome.md): once for each version, or whenever asked
    void insertPhotos(const QStringList &paths);    // Insert > Photo, with the photos picked
    // Where Jotter keeps what the heckler in Claude's window said about this document (Heckler::sidePath),
    // begun if it is not there yet. "": the document has no file to keep it beside.
    QString sidelines();
    void restoreLeftover(const QString &file);  // one of them, in this window (jotter --restore file)
    static bool elsewhere(const QString &path, bool show = true);   // another window has this file (and comes forward)
    // The version a release has for this kind of machine. A release that
    // went out before its Mac build was made carries the one before's, and
    // says so in what that file is shown as ("Jotter 0.9.0 for Mac"): on a
    // Mac that is the version there is.
    static QString versionOffered(const QJsonObject &release, bool mac);
    void learnFolder(const QString &folder);    // Cell > Seen Before > Learn a Folder, once it is known which (see recall.h)
    void linkCell();                    // the cursor's cell becomes the function it was seen as: it follows the file from now on
    void unlinkCell();
    int relink(bool asked);             // linked cells take their files' text again; asked: say what came of it. How many changed
    void librariesOutdated(const QJsonObject &newest);     // what pip could update (package -> newest version): shown in the Libraries list

    bool makeVariable(const QString &name, QString *why);   // what is selected in a cell becomes the environment variable of that name
protected:
    void closeEvent(QCloseEvent *e) override;
    void changeEvent(QEvent *e) override;

private:
    void buildUi();
    void addStoryboard(QMenu *view);
    void addFrame();
    void applySettings();
    void updateTitle();
    void updateState();
    void updateWords();
    void updateHideAll();

    void newWindow();
    void openDialog();
    void importDialog();
    void dropped(const QStringList &paths);
    bool pristine() const;
    bool save();
    bool saveProgram();
    void reload();                      // the document as its file is now
    bool saveAs();
    void page(QByteArray *text, QStringList *pictures) const;
    QString keep();                     // the page as it is now, into the document's history of saves
    void keepFound();
    void throughSaves(bool back);       // Undo and Redo, when they run out of what was typed
    bool maybeSave();
    void exportHtml();
    void exportPdf();
    QString documentTitle() const;
    void addRecent(const QString &path);
    void fillRecent();

    void showFind(bool replace);
    bool find(bool backward);
    void replaceOne();
    void replaceAll();

    void zoomBy(int steps);
    void pickFace(const QString &name);
    void updateFace();
    void setPart(int index);
    QString blank() const;
    void insertPicture();
    void insertTable();
    void insertPlot();
    void insertMeme();
    void insertPhoto();
    void openSidelines();
    void insertDatabase();
    void editEnvironment();
    bool openEnvironment(QString *text, bool mayForget);
    void keepEnvironment(const QString &text);      // the variables' text, kept (sealed, if they are under a password) and given to the cells
    static QString withVariable(const QString &text, const QString &name, const QString &value);   // ...with NAME=value in it
    void makeVariable();                            // what is selected in a cell becomes one of them, by a name that is asked for (below: or by this one)
    void checkForUpdates();
    void loadLibraries();
    void checkLibraries();              // ask pip which libraries are out of date (the network: when Jotter starts, and when asked)
    void markOutdated();
    void updateLibraries(const QStringList &packages);
    void libraryMenu(const QPoint &at);
    void learnAgain();
    void fillForget();
    void updateSeen();
    void showNotice();

    QString recoveryFile() const;
    void writeRecovery();
    void clearRecovery();
    bool restoreFrom(const QString &file, const QString &path);

    bool mine(const QString &path) const;
    bool claim(const QString &path, bool show = true);
    void comeForward();

    Editor *m_editor = nullptr;
    Storyboard *m_storyboard = nullptr;     // frames to doodle in, down the right side...
    QDockWidget *m_board = nullptr;         // ...and the panel it is in
    QString m_path;
    QLocalServer *m_claim = nullptr;    // where this window answers for its file: there is one window to a file
    QString m_program;                  // the file is not a document but one cell's text, in this language ("": a document)
    bool m_crlf = false;                // ...and its lines ended the Windows way,
    QByteArray m_codec, m_bom;          // ...it was not in UTF-8 but this (see decodeText), and began with this mark,
    int m_trailing = 1;                 // ...and ended in this many line ends
    QString m_shown;                    // the save the page was last set to, going through them
    QByteArray m_found;                 // the document as it was opened, until it is known to be among its saves
    QStringList m_foundPictures;
    QSettings m_settings;
    QString m_envPassword;              // of the environment variables, once it was given in this window
    bool m_envAsked = false;            // ...or was asked for when a cell ran, and not given
    QTimer m_recoveryTimer, m_wordTimer, m_seenTimer;
    Recall m_recall;                    // code seen before: the folders that were learned
    QLabel *m_seen = nullptr;           // where the cursor's cell was seen, at the foot of the window
    QLabel *m_named = nullptr;          // ...and whose the name under the cursor is
    struct There { QString file; int line = 0; };
    There m_seenAt, m_namedAt;          // what a click on each of them opens
    QAction *m_freshOn = nullptr;
    QMenu *m_twice = nullptr;
    bool m_freshening = false;
    QElapsedTimer m_freshened;          // since the learned folders were last looked through
    void fillTwice();
    void openThere(const There &there);
    bool m_toldMissing = false;         // that a linked cell's folder is not on this machine: said once a document
    QAction *m_seenOn = nullptr;
    QMenu *m_forget = nullptr;
    QPushButton *m_noticeButton = nullptr;
    QWidget *m_findBar = nullptr;
    QDockWidget *m_shortcuts = nullptr, *m_libraries = nullptr;
    QDockWidget *m_folders = nullptr;   // the folders that were learned, and the files in them: View > Learned Folders
    QTreeWidget *m_folderTree = nullptr;
    QString m_foldersShown;             // what the tree was made from: it is made again when that is not what is learned now
    void fillFolders();
    QDockWidget *m_claude = nullptr;    // Claude's own window, beside the document: View > Claude
    ClaudePanel *m_claudePanel = nullptr;
    QDockWidget *m_thesaurus = nullptr; // the thesaurus and rhymes for a word: View > Thesaurus && Rhymes
    QLineEdit *m_wordFind = nullptr;
    QTreeWidget *m_wordTree = nullptr;
    QTextBrowser *m_wordMeans = nullptr;   // what it means, above the synonyms and rhymes
    void lookUp(const QString &word);
    QString wordAtCursor(int *start = nullptr, int *end = nullptr) const;
    void setColours(const QString &name);
    QTreeWidget *m_libraryList = nullptr;
    QLabel *m_libraryPython = nullptr;
    QLineEdit *m_libraryFind = nullptr;
    QProcess *m_libraryLister = nullptr, *m_libraryChecker = nullptr, *m_libraryUpdater = nullptr;
    QHash<QString, QString> m_outdated; // libraries pip could update: the package, and its newest version
    QDateTime m_librariesAt;            // when the folder cells install libraries into last changed, as far as the panel knows
    QLineEdit *m_find = nullptr, *m_replace = nullptr;
    QComboBox *m_style = nullptr, *m_face = nullptr;
    QMenu *m_faces = nullptr, *m_script = nullptr;
    QLabel *m_words = nullptr, *m_kernel = nullptr;
    QMenu *m_recent = nullptr;
    QAction *m_bold = nullptr, *m_italic = nullptr, *m_underline = nullptr, *m_strike = nullptr, *m_code = nullptr,
            *m_bullets = nullptr, *m_numbers = nullptr, *m_checks = nullptr, *m_stop = nullptr, *m_dark = nullptr,
            *m_spell = nullptr, *m_hideAll = nullptr, *m_quote = nullptr, *m_scriptMode = nullptr;
    QAction *m_aligns[4] = {};          // left, centre, right, justified
    QMenu *m_inks[2] = {};              // text colour, highlight
};

}  // namespace jot
