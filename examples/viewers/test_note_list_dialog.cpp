#include "src/notes/NoteListDialog.h"
#include "src/notes/NoteStore.h"

#include <QApplication>
#include <QClipboard>
#include <QHash>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <iostream>

using namespace segment_puzzler::notes;

namespace {

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}

} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);

    NoteStore store;
    store.addNote(NoteEntry{{}, {}, QStringLiteral("Alpha membrane"), {10, 20, 30}, {}, {}, {}});
    store.addNote(NoteEntry{{}, {}, QStringLiteral("Beta split"), {40, 50, 60}, {}, {}, {}});
    store.addNote(NoteEntry{{}, {}, QStringLiteral("Gamma check"), {70, 80, 90}, {}, {}, {}});

    NoteListDialog dialog(&store);
    dialog.setMarkdownHeaderProvider([]() {
        NoteMarkdownHeader header;
        NoteLayerState img;
        img.name = QStringLiteral("WGA");
        img.kind = LayerKind::Image;
        img.path = QStringLiteral("/data/WGA.nrrd");
        header.openLayers.push_back(img);
        return header;
    });
    dialog.show();
    app.processEvents();

    int activationCount = 0;
    QString lastActivatedId;
    QObject::connect(&dialog, &NoteListDialog::noteActivated,
                     [&](const QString &id, bool) {
                         ++activationCount;
                         lastActivatedId = id;
                     });

    auto *tableView = dialog.findChild<QTableView *>();
    expect(tableView != nullptr, "table view exists");

    // Focusing an unselected table must NOT activate row 0.
    tableView->setFocus(Qt::TabFocusReason);
    app.processEvents();
    expect(activationCount == 0, "focusing table with no selection must not emit noteActivated");

    // Select n-001 without activating, then type a filter that hides n-001: must NOT jump/restore layers!
    dialog.selectNoteById(QStringLiteral("n-001"));
    expect(dialog.selectedNoteId() == QStringLiteral("n-001"), "n-001 selected");
    expect(activationCount == 0, "programmatic selectNoteById must not emit noteActivated");

    auto *searchEdit = dialog.findChild<QLineEdit *>();
    expect(searchEdit != nullptr, "search box exists");
    searchEdit->setText(QStringLiteral("Gamma"));
    app.processEvents();
    expect(activationCount == 0, "filtering in search box must not emit noteActivated");
    expect(dialog.selectedNoteId().isEmpty(), "hiding selected row clears selection");

    // Selecting the surviving search result (row 0 = n-003) must activate it once.
    tableView->selectRow(0);
    app.processEvents();
    expect(activationCount == 1 && lastActivatedId == QStringLiteral("n-003"),
           "selecting filtered search result activates n-003 once");

    // Clear filter: n-003 stays selected without re-activating.
    searchEdit->clear();
    app.processEvents();
    expect(activationCount == 1, "clearing filter must not emit noteActivated");
    expect(dialog.selectedNoteId() == QStringLiteral("n-003"), "surviving selection preserved on clear");

    QHash<QString, QPushButton *> buttons;
    for (auto *btn : dialog.findChildren<QPushButton *>()) {
        expect(!btn->autoDefault(), "dialog buttons must have autoDefault=false");
        buttons.insert(btn->text(), btn);
    }
    for (const auto *name : {"Copy", "Copy All", "Edit", "Delete", "Save..."}) {
        if (!buttons.contains(name)) {
            std::cerr << "Missing button " << name << '\n';
            return 1;
        }
    }
    buttons["Copy"]->click();
    const QString copiedSingle = QApplication::clipboard()->text();
    expect(copiedSingle.startsWith(QStringLiteral("## SegmentPuzzler Notes"))
               && copiedSingle.contains(QStringLiteral("/data/WGA.nrrd"))
               && copiedSingle.contains(QStringLiteral("n-003"))
               && !copiedSingle.contains(QStringLiteral("n-001")),
           "Single Copy prepends window context header and exports only selected note");
    buttons["Copy All"]->click();
    const QString copied = QApplication::clipboard()->text();
    const int posHeader = copied.indexOf(QStringLiteral("## SegmentPuzzler Notes"));
    const int posOpenFile = copied.indexOf(QStringLiteral("/data/WGA.nrrd"));
    const int pos1 = copied.indexOf(QStringLiteral("n-001"));
    const int pos2 = copied.indexOf(QStringLiteral("n-002"));
    const int pos3 = copied.indexOf(QStringLiteral("n-003"));
    expect(posHeader == 0 && posOpenFile > posHeader && pos1 > posOpenFile,
           "Copy All prepends window context header with open files");
    expect(pos1 >= 0 && pos2 > pos1 && pos3 > pos2, "Copy All exports notes in ascending ID order");

    // Keep Gamma and Alpha selected across sorting, without navigating to either.
    tableView->selectionModel()->select(tableView->model()->index(0, 0),
                                       QItemSelectionModel::Select | QItemSelectionModel::Rows);
    tableView->sortByColumn(0, Qt::DescendingOrder);
    expect(!buttons["Edit"]->isEnabled() && buttons["Delete"]->isEnabled(),
           "multiple notes can be deleted but not edited together");
    buttons["Copy"]->click();
    const auto selected = QApplication::clipboard()->text();
    expect(selected.count("## SegmentPuzzler Notes") == 1 && selected.contains("n-003")
               && selected.indexOf("n-001") > selected.indexOf("n-003") && !selected.contains("n-002"),
           "Copy uses only selected rows in table order with one header");

    QTemporaryDir tmp;
    const auto path = tmp.filePath("notes.json");
    expect(store.saveToFile(path), "save before deleting");
    int changes = 0;
    QObject::connect(&store, &NoteStore::notesChanged, [&]() { ++changes; });
    for (auto answer : {QMessageBox::Cancel, QMessageBox::Yes}) {
        QTimer::singleShot(0, [answer]() {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (box) box->button(answer)->click();
        });
        buttons["Delete"]->click();
        if (answer == QMessageBox::Cancel) expect(store.count() == 3, "cancel keeps all notes");
    }
    expect(changes == 1 && store.count() == 1 && store.findById("n-002"),
           "one change deletes exactly the selected notes");
    expect(activationCount == 1 && !buttons["Copy"]->isEnabled(), "bulk actions clear selection without jumping");
    dialog.selectNoteById("n-002");
    buttons["Delete"]->click();
    expect(store.isEmpty() && buttons["Save..."]->isEnabled(), "empty changes can be saved");
    expect(store.saveToFile(path) && !buttons["Save..."]->isEnabled(), "saving empty file disables Save");

    if (g_failures > 0) {
        std::cerr << g_failures << " test failure(s)\n";
        return 1;
    }
    std::cout << "test_NoteListDialog passed\n";
    return 0;
}
