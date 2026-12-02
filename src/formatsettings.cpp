// The Settings dialog's Image Formats tab (D-58, D-61, D-78): every extension this build opens, its
// formats and the decoder tried first with its version, straight from the format registry (D-38),
// with a search in every column. Split from settingsdialog.cpp (D-08, D-130).
#include "settings.h"

#include "appearance.h"
#include "formats.h"

#include <QAction>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QTableWidget>
#include <QVBoxLayout>

#include <memory>
#include <utility>

namespace {

// An extension, shown left to right and sorted without the isolation marks: with them, ".avif"
// + PDI sorted after ".avifs".
class ExtensionItem final : public QTableWidgetItem {
public:
    explicit ExtensionItem(const QString &suffix) : QTableWidgetItem(leftToRight(suffix))
    {
        setData(Qt::UserRole, suffix);
    }
    bool operator<(const QTableWidgetItem &other) const override
    {
        return data(Qt::UserRole).toString() < other.data(Qt::UserRole).toString();
    }
};

} // namespace

QWidget *SettingsDialog::buildFormatsTab()
{
    auto *formatsPage = new QWidget;
    auto *formatsLayout = new QVBoxLayout(formatsPage);
    const QList<SuffixRow> suffixRows = supportedSuffixTable();
    //: %1: how many file name extensions the viewer opens, e.g. "134".
    auto *formatsTotal = new QLabel(tr("Total supported image formats: %1").arg(QLocale().toString(suffixRows.size())));
    formatsTotal->setAlignment(Qt::AlignTrailing | Qt::AlignVCenter);
    formatsLayout->addWidget(formatsTotal);
    // A search in every column but "#" (D-78), in the table's room: the dialog keeps its height.
    auto *formatsSearch = new QLineEdit;
    //: Placeholder of the field that filters the table of image formats.
    formatsSearch->setPlaceholderText(tr("Search extensions, formats and decoders"));
    formatsSearch->setClearButtonEnabled(true);
    // A magnifying glass at the field's start says "search" at a glance; a click on it goes to the field.
    QAction *searchMark = formatsSearch->addAction(searchIcon(formatsSearch->palette().color(QPalette::PlaceholderText)),
                                                   QLineEdit::LeadingPosition);
    searchMark->setText(tr("Search"));
    connect(searchMark, &QAction::triggered, formatsSearch, [formatsSearch] { formatsSearch->setFocus(); });
    auto *searchRow = new QHBoxLayout;
    auto *searchLabel = new QLabel(tr("Search:")); // names the field for screen readers too
    searchLabel->setBuddy(formatsSearch);
    searchRow->addWidget(searchLabel);
    searchRow->addWidget(formatsSearch, 1);
    formatsLayout->addLayout(searchRow);
    auto *formatsTable = new QTableWidget(int(suffixRows.size()), 5);
    // "#" is a symbol, the same in every language: it numbers the rows.
    formatsTable->setHorizontalHeaderLabels({QStringLiteral("#"), tr("Extension"), tr("Format"), tr("Decoder"), tr("Decoder version")});
    formatsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    formatsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    formatsTable->verticalHeader()->hide();
    formatsTable->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    for (int row = 0; row < suffixRows.size(); ++row) {
        const SuffixRow &r = suffixRows.at(row);
        auto *number = new QTableWidgetItem;
        number->setTextAlignment(Qt::AlignTrailing | Qt::AlignVCenter);
        formatsTable->setItem(row, 0, number);
        // Isolated left to right: in Arabic and Urdu ".jxl" read "jxl." (as the Shortcuts tab's keys).
        formatsTable->setItem(row, 1, new ExtensionItem(r.suffix));
        formatsTable->setItem(row, 2, new QTableWidgetItem(r.formats));
        formatsTable->setItem(row, 3, new QTableWidgetItem(r.decoder));
        formatsTable->setItem(row, 4, new QTableWidgetItem(r.version));
    }
    // "#" counts the rows as shown, 1 to the number shown, whatever the order and the search, and
    // is not a sort key: a click on it changes nothing. The table sorts itself here rather than
    // through the view's own sorting, which would sort again by "#" whenever its numbers change.
    // The search matches the extension without its isolation marks (".cr" finds ".cr2"), in any case.
    const auto renumber = [formatsTable, formatsSearch] {
        const QString text = formatsSearch->text().trimmed();
        int shown = 0;
        for (int row = 0; row < formatsTable->rowCount(); ++row) {
            bool match = text.isEmpty();
            for (int column = 1; column < formatsTable->columnCount() && !match; ++column) {
                const QTableWidgetItem *item = formatsTable->item(row, column);
                match = (column == 1 ? item->data(Qt::UserRole).toString() : item->text()).contains(text, Qt::CaseInsensitive);
            }
            formatsTable->setRowHidden(row, !match);
            if (match)
                formatsTable->item(row, 0)->setData(Qt::DisplayRole, ++shown);
        }
    };
    connect(formatsSearch, &QLineEdit::textChanged, formatsTable, renumber);
    QHeaderView *formatsHeader = formatsTable->horizontalHeader();
    formatsHeader->setSectionsClickable(true);
    formatsHeader->setSortIndicatorShown(true);
    formatsTable->sortItems(1, Qt::AscendingOrder); // by extension
    formatsHeader->setSortIndicator(1, Qt::AscendingOrder);
    renumber();
    auto sorted = std::make_shared<std::pair<int, Qt::SortOrder>>(1, Qt::AscendingOrder);
    connect(formatsHeader, &QHeaderView::sortIndicatorChanged, formatsTable,
            [formatsTable, formatsHeader, renumber, sorted](int column, Qt::SortOrder order) {
                if (column == 0) { // the header moved its indicator to "#": back where it was
                    const QSignalBlocker block(formatsHeader);
                    formatsHeader->setSortIndicator(sorted->first, sorted->second);
                    return;
                }
                *sorted = {column, order};
                formatsTable->sortItems(column, order);
                renumber();
            });
    // The table sizes its columns to their contents; Format and Decoder share what is left,
    // equally, so the two are as wide as each other and the widest.
    formatsHeader->setSectionResizeMode(QHeaderView::ResizeToContents);
    formatsHeader->setSectionResizeMode(2, QHeaderView::Stretch);
    formatsHeader->setSectionResizeMode(3, QHeaderView::Stretch);
    formatsLayout->addWidget(formatsTable, 1);
    return formatsPage;
}
