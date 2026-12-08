#pragma once

#include "src/notes/NoteStore.h"

#include <QDialog>
#include <QPointer>
#include <QString>
#include <functional>
#include <optional>

class QCheckBox;
class QLineEdit;
class QPushButton;
class QSortFilterProxyModel;
class QStandardItemModel;
class QTableView;

namespace segment_puzzler::notes {

// Opens a note text dialog where Enter submits and Shift+Enter inserts a newline.
std::optional<QString> promptForNoteText(QWidget *parent,
                                         const QString &title,
                                         const QString &label,
                                         const QString &initialText = {},
                                         bool swallowInitialKeyTRepeat = false);

class NoteListDialog : public QDialog {
    Q_OBJECT
public:
    using MarkdownHeaderProvider = std::function<NoteMarkdownHeader()>;

    explicit NoteListDialog(NoteStore *store, QWidget *parent = nullptr);

    void setMarkdownHeaderProvider(MarkdownHeaderProvider provider);
    QString selectedNoteId() const;
    void selectNoteById(const QString &id);
    bool restoreLayersEnabled() const;
    void setShowNotesChecked(bool visible);

signals:
    void noteSelected(const QString &noteId);
    void noteActivated(const QString &noteId, bool restoreLayers);
    void showNotesToggled(bool visible);
    void loadRequested();
    void saveRequested();
    void statusMessageRequested(const QString &message, int timeoutMs);

private:
    void rebuildModel();
    void updateButtonStates();
    void updateWindowTitle();
    void onEditClicked();
    void onDeleteClicked();
    void copyNotes(bool allVisible);

    QPointer<NoteStore> m_store;
    QLineEdit *m_searchEdit = nullptr;
    QCheckBox *m_restoreLayersCheck = nullptr;
    QCheckBox *m_showNotesCheck = nullptr;
    QStandardItemModel *m_model = nullptr;
    QSortFilterProxyModel *m_proxy = nullptr;
    QTableView *m_tableView = nullptr;
    QPushButton *m_editButton = nullptr;
    QPushButton *m_deleteButton = nullptr;
    QPushButton *m_copyButton = nullptr;
    QPushButton *m_copyAllButton = nullptr;
    QPushButton *m_loadButton = nullptr;
    QPushButton *m_saveButton = nullptr;
    MarkdownHeaderProvider m_headerProvider;
    bool m_suppressNavigation = false;
};

} // namespace segment_puzzler::notes
