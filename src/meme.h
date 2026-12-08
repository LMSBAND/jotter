// Insert > Meme: a picture with words on it, the way memes are made.
//
// The picture is one of the templates memes are usually made on (the most used
// ones, from imgflip.com, fetched when asked for: see data/meme_worker.py), or
// any picture of the user's own. The words go on it in the lettering memes use:
// the classic white capitals with a black edge, top and bottom (Impact where
// the computer has it, otherwise Anton, which ships with Jotter and looks the
// same), or the newer kind, a caption on white above the picture (Arial,
// Helvetica or Roboto). What comes out is an ordinary picture in the document.
#pragma once

#include <QDialog>
#include <QImage>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProcess;
class QPushButton;

namespace jot {

struct MemeSpec {
    enum Style { Classic, Caption };
    Style style = Classic;
    QString top, bottom;        // a caption has only the top
    QString family;             // "" for the style's own lettering
    bool capitals = true;
};

QString memeFamily(MemeSpec::Style style);          // the style's own lettering, as this computer has it
QString memeFont(const QString &name);              // "impact", "caption", "comic", "typewriter": its family
QImage renderMeme(const QImage &picture, const MemeSpec &spec);

class MemeDialog : public QDialog
{
    Q_OBJECT
public:
    explicit MemeDialog(QWidget *parent = nullptr);
    ~MemeDialog() override;
    QImage meme() const;        // what is to go in the document
    QString words() const;      // ...and what it says, for its alt text

private:
    void openPicture();
    void pastePicture();
    void setPicture(const QImage &image);
    void loadTemplates();
    void filterTemplates(const QString &text);
    void styleChanged();
    void refresh();
    MemeSpec spec() const;

    QImage m_picture;
    QLabel *m_preview = nullptr, *m_note = nullptr;
    QListWidget *m_templates = nullptr;
    QLineEdit *m_find = nullptr, *m_top = nullptr, *m_bottom = nullptr;
    QComboBox *m_style = nullptr, *m_font = nullptr;
    QCheckBox *m_capitals = nullptr;
    QPushButton *m_fetch = nullptr, *m_insert = nullptr;
    QProcess *m_worker = nullptr;
    QByteArray m_pending;       // what the worker has printed of a line that is not finished yet
};

}  // namespace jot
