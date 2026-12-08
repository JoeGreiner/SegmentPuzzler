#include "src/notes/NoteListDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QTableView>
#include <QVBoxLayout>

namespace segment_puzzler::notes {

namespace {

class NoteTextEditKeyFilter : public QObject {
public:
    NoteTextEditKeyFilter(QDialog *dialog, bool swallowKeyTRepeat, QObject *parent = nullptr)
        : QObject(parent), m_dialog(dialog), m_swallowingKeyT(swallowKeyTRepeat) {}

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::KeyPress) {
            const auto *keyEvent = static_cast<QKeyEvent *>(event);
            if (m_swallowingKeyT) {
                if (keyEvent->key() == Qt::Key_T && keyEvent->isAutoRepeat()) {
                    return true;
                }
                m_swallowingKeyT = false;
            }
            if ((keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter)
                && !(keyEvent->modifiers() & Qt::ShiftModifier)) {
                if (m_dialog != nullptr) {
                    m_dialog->accept();
                }
                return true;
            }
        } else if (m_swallowingKeyT && event->type() == QEvent::KeyRelease) {
            const auto *keyEvent = static_cast<QKeyEvent *>(event);
            if (keyEvent->key() == Qt::Key_T && !keyEvent->isAutoRepeat()) {
                m_swallowingKeyT = false;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QDialog *m_dialog = nullptr;
    bool m_swallowingKeyT = false;
};

enum Column {
    ColId = 0,
    ColXyz = 1,
    ColLabel = 2,
    ColText = 3,
    ColCount = 4
};

QString formatLabelsCell(const NoteLabels &labels) {
    if (labels.segmentation.has_value() && labels.working.has_value()) {
        return QStringLiteral("%1 (sv:%2)").arg(*labels.segmentation).arg(*labels.working);
    }
    if (labels.segmentation.has_value()) {
        return QString::number(*labels.segmentation);
    }
    if (labels.working.has_value()) {
        return QStringLiteral("sv:%1").arg(*labels.working);
    }
    return QStringLiteral("-");
}

QString singleLinePreview(const QString &text) {
    QString collapsed = text.trimmed();
    collapsed.replace(QLatin1Char('\r'), QLatin1Char(' '));
    collapsed.replace(QLatin1Char('\n'), QStringLiteral(" / "));
    return collapsed;
}

} // namespace

std::optional<QString> promptForNoteText(QWidget *parent,
                                         const QString &title,
                                         const QString &label,
                                         const QString &initialText,
                                         bool swallowInitialKeyTRepeat) {
    QInputDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setLabelText(label);
    dialog.setOption(QInputDialog::UsePlainTextEditForTextInput, true);
    dialog.setTextValue(initialText);
    dialog.resize(420, 220);

    NoteTextEditKeyFilter keyFilter(&dialog, swallowInitialKeyTRepeat);
    if (auto *textEdit = dialog.findChild<QPlainTextEdit *>()) {
        textEdit->setPlaceholderText(QObject::tr("Enter to accept, Shift+Enter for a new line"));
        textEdit->installEventFilter(&keyFilter);
    }

    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return dialog.textValue();
}

NoteListDialog::NoteListDialog(NoteStore *store, QWidget *parent)
    : QDialog(parent, Qt::Window), m_store(store) {
    resize(680, 380);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(10, 10, 10, 10);
    rootLayout->setSpacing(8);

    // Top controls: live search + view toggles
    auto *topRow = new QHBoxLayout();
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText(tr("Search notes (text, XYZ, label)..."));
    m_searchEdit->setClearButtonEnabled(true);

    m_restoreLayersCheck = new QCheckBox(tr("Restore layers && LUTs"), this);
    m_restoreLayersCheck->setChecked(true);
    m_restoreLayersCheck->setToolTip(
        tr("When jumping to a note, also restore its saved layer visibility, opacity, blend mode, and LUT range."));

    m_showNotesCheck = new QCheckBox(tr("Show notes"), this);
    m_showNotesCheck->setChecked(true);
    m_showNotesCheck->setToolTip(tr("Show or hide note pins and labels in the slice viewers (F5)."));

    topRow->addWidget(m_searchEdit, 1);
    topRow->addWidget(m_restoreLayersCheck);
    topRow->addWidget(m_showNotesCheck);
    rootLayout->addLayout(topRow);

    // Table model + proxy + view
    m_model = new QStandardItemModel(0, ColCount, this);
    m_model->setHorizontalHeaderLabels({tr("ID"), tr("XYZ"), tr("Label"), tr("Text")});

    m_proxy = new QSortFilterProxyModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_proxy->setFilterKeyColumn(-1);

    m_tableView = new QTableView(this);
    m_tableView->setModel(m_proxy);
    m_tableView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tableView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tableView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tableView->setAlternatingRowColors(true);
    m_tableView->setSortingEnabled(true);
    m_tableView->sortByColumn(ColId, Qt::AscendingOrder);
    m_tableView->verticalHeader()->setVisible(false);
    m_tableView->horizontalHeader()->setStretchLastSection(true);
    m_tableView->horizontalHeader()->setSectionResizeMode(ColId, QHeaderView::ResizeToContents);
    m_tableView->horizontalHeader()->setSectionResizeMode(ColXyz, QHeaderView::ResizeToContents);
    m_tableView->horizontalHeader()->setSectionResizeMode(ColLabel, QHeaderView::ResizeToContents);
    rootLayout->addWidget(m_tableView, 1);

    // Bottom action row
    auto *buttonRow = new QHBoxLayout();
    m_editButton = new QPushButton(tr("Edit"), this);
    m_deleteButton = new QPushButton(tr("Delete"), this);
    m_copyButton = new QPushButton(tr("Copy"), this);
    m_copyButton->setToolTip(tr("Copy selected notes as Markdown in table order (%1).")
                                 .arg(QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText)));
    m_deleteButton->setToolTip(tr("Delete selected notes. Deleting multiple notes requires confirmation."));
    m_copyAllButton = new QPushButton(tr("Copy All"), this);
    m_copyAllButton->setToolTip(tr("Copy all visible notes as Markdown to the clipboard."));
    m_loadButton = new QPushButton(tr("Load..."), this);
    m_saveButton = new QPushButton(tr("Save..."), this);
    for (QPushButton *btn : {m_editButton, m_deleteButton, m_copyButton, m_copyAllButton, m_loadButton, m_saveButton}) {
        btn->setAutoDefault(false);
    }

    buttonRow->addWidget(m_editButton);
    buttonRow->addWidget(m_deleteButton);
    buttonRow->addSpacing(8);
    buttonRow->addWidget(m_copyButton);
    buttonRow->addWidget(m_copyAllButton);
    buttonRow->addStretch(1);
    buttonRow->addWidget(m_loadButton);
    buttonRow->addWidget(m_saveButton);
    rootLayout->addLayout(buttonRow);

    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_suppressNavigation = true;
        m_proxy->setFilterFixedString(text);
        m_suppressNavigation = false;
        updateButtonStates();
        emit noteSelected(selectedNoteId());
    });

    connect(m_showNotesCheck, &QCheckBox::toggled, this, &NoteListDialog::showNotesToggled);

    connect(m_tableView->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, [this]() {
                if (m_suppressNavigation) {
                    return;
                }
                updateButtonStates();
                const QString id = selectedNoteId();
                emit noteSelected(id);
                // A plain click keeps the current row selected, Ctrl-click can deselect it.
                if (!id.isEmpty() && m_tableView->selectionModel()->isSelected(m_tableView->currentIndex())) {
                    emit noteActivated(id, restoreLayersEnabled());
                }
            });

    connect(m_tableView, &QTableView::activated, this, [this](const QModelIndex &index) {
        if (m_suppressNavigation || !index.isValid()) {
            return;
        }
        const QString id = selectedNoteId();
        if (!id.isEmpty() && id == index.siblingAtColumn(ColId).data().toString()) {
            emit noteActivated(id, restoreLayersEnabled());
        }
    });

    connect(m_editButton, &QPushButton::clicked, this, &NoteListDialog::onEditClicked);
    connect(m_deleteButton, &QPushButton::clicked, this, &NoteListDialog::onDeleteClicked);
    connect(m_copyButton, &QPushButton::clicked, this, [this]() { copyNotes(false); });
    connect(m_copyAllButton, &QPushButton::clicked, this, [this]() { copyNotes(true); });
    auto *copyShortcut = new QShortcut(QKeySequence::Copy, m_tableView);
    copyShortcut->setContext(Qt::WidgetShortcut);
    connect(copyShortcut, &QShortcut::activated, m_copyButton, &QPushButton::click);
    auto *clearSelection = new QShortcut(Qt::Key_Escape, m_tableView);
    clearSelection->setContext(Qt::WidgetShortcut);
    clearSelection->setAutoRepeat(false);
    connect(clearSelection, &QShortcut::activated, this, [this]() {
        if (m_tableView->selectionModel()->hasSelection()) {
            m_tableView->clearSelection();
        } else {
            reject();
        }
    });
    connect(m_loadButton, &QPushButton::clicked, this, &NoteListDialog::loadRequested);
    connect(m_saveButton, &QPushButton::clicked, this, &NoteListDialog::saveRequested);

    if (m_store != nullptr) {
        connect(m_store, &NoteStore::notesChanged, this, &NoteListDialog::rebuildModel);
        connect(m_store, &NoteStore::dirtyChanged, this, &NoteListDialog::updateWindowTitle);
        connect(m_store, &NoteStore::dirtyChanged, this, &NoteListDialog::updateButtonStates);
        connect(m_store, &NoteStore::filePathChanged, this, &NoteListDialog::updateWindowTitle);
    }

    rebuildModel();
    updateWindowTitle();
}

void NoteListDialog::setMarkdownHeaderProvider(MarkdownHeaderProvider provider) {
    m_headerProvider = std::move(provider);
}

QString NoteListDialog::selectedNoteId() const {
    const QModelIndexList rows = m_tableView->selectionModel()->selectedRows(ColId);
    return rows.size() == 1 ? rows.front().data().toString() : QString();
}

void NoteListDialog::selectNoteById(const QString &id) {
    m_suppressNavigation = true;
    m_tableView->clearSelection();
    m_tableView->setCurrentIndex(QModelIndex());
    if (!id.isEmpty()) {
        for (int row = 0; row < m_proxy->rowCount(); ++row) {
            const QModelIndex idx = m_proxy->index(row, ColId);
            if (idx.data().toString() == id) {
                m_tableView->selectRow(row);
                m_tableView->setCurrentIndex(idx);
                m_tableView->scrollTo(idx);
                break;
            }
        }
    }
    m_suppressNavigation = false;
    updateButtonStates();
    emit noteSelected(selectedNoteId());
}

bool NoteListDialog::restoreLayersEnabled() const {
    return m_restoreLayersCheck->isChecked();
}

void NoteListDialog::setShowNotesChecked(bool visible) {
    const QSignalBlocker blocker(m_showNotesCheck);
    m_showNotesCheck->setChecked(visible);
}

void NoteListDialog::rebuildModel() {
    const QString previousSelection = selectedNoteId();
    m_suppressNavigation = true;

    m_model->removeRows(0, m_model->rowCount());
    if (m_store != nullptr) {
        for (const auto &note : m_store->notes()) {
            auto *idItem = new QStandardItem(note.id);

            const QString xyzText = QStringLiteral("%1, %2, %3")
                                        .arg(note.voxel[0])
                                        .arg(note.voxel[1])
                                        .arg(note.voxel[2]);
            auto *xyzItem = new QStandardItem(xyzText);
            auto *labelItem = new QStandardItem(formatLabelsCell(note.labelsAtVoxel));
            auto *textItem = new QStandardItem(singleLinePreview(note.text));
            textItem->setToolTip(note.text);

            m_model->appendRow({idItem, xyzItem, labelItem, textItem});
        }
    }

    m_suppressNavigation = false;
    selectNoteById(previousSelection);
}

void NoteListDialog::updateButtonStates() {
    const auto selectedCount = m_tableView->selectionModel()->selectedRows(ColId).size();

    m_editButton->setEnabled(selectedCount == 1);
    m_deleteButton->setEnabled(selectedCount > 0);
    m_copyButton->setEnabled(selectedCount > 0);
    m_copyAllButton->setEnabled(m_proxy->rowCount() > 0);
    m_saveButton->setEnabled(m_store && (!m_store->isEmpty() || m_store->isDirty()));
}

void NoteListDialog::updateWindowTitle() {
    QString title = tr("Notes");
    if (m_store != nullptr) {
        if (!m_store->filePath().isEmpty()) {
            title += QStringLiteral(" — ") + QFileInfo(m_store->filePath()).fileName();
        }
        if (m_store->isDirty()) {
            title += QStringLiteral(" *");
        }
    }
    setWindowTitle(title);
}

void NoteListDialog::onEditClicked() {
    if (m_store == nullptr) {
        return;
    }
    const QString id = selectedNoteId();
    const NoteEntry *note = m_store->findById(id);
    if (note == nullptr) {
        return;
    }

    const auto updated = promptForNoteText(
        this,
        tr("Edit Note %1").arg(note->id),
        tr("Note text (%1, %2, %3):")
            .arg(note->voxel[0])
            .arg(note->voxel[1])
            .arg(note->voxel[2]),
        note->text,
        false);
    if (updated.has_value()) {
        const QString trimmed = updated->trimmed();
        if (trimmed.isEmpty()) {
            emit statusMessageRequested(tr("Note text cannot be empty."), 2500);
            return;
        }
        m_store->updateNoteText(id, trimmed);
    }
}

void NoteListDialog::onDeleteClicked() {
    QSet<QString> ids;
    for (const auto &index : m_tableView->selectionModel()->selectedRows(ColId)) {
        ids.insert(index.data().toString());
    }
    if (ids.size() > 1 && QMessageBox::question(
            this, tr("Delete Notes"), tr("Delete %1 selected notes?").arg(ids.size()),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }
    if (m_store && !ids.isEmpty()) {
        m_store->removeNotes(ids);
    }
}

void NoteListDialog::copyNotes(bool allVisible) {
    if (!m_store) {
        return;
    }
    std::vector<NoteEntry> notes;
    for (int row = 0; row < m_proxy->rowCount(); ++row) {
        if (allVisible || m_tableView->selectionModel()->isRowSelected(row)) {
            const auto source = m_proxy->mapToSource(m_proxy->index(row, ColId));
            notes.push_back(m_store->notes().at(source.row()));
        }
    }
    if (notes.empty()) {
        return;
    }
    if (QClipboard *cb = QApplication::clipboard(); cb != nullptr) {
        const auto header = m_headerProvider ? std::optional<NoteMarkdownHeader>(m_headerProvider()) : std::nullopt;
        cb->setText(formatNotesAsMarkdown(notes, header));
        emit statusMessageRequested(
            tr("Copied %1 note(s) to clipboard.").arg(notes.size()), 3000);
    }
}

} // namespace segment_puzzler::notes
