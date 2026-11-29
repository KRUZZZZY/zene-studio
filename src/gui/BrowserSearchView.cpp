/*
 * BrowserSearchView.cpp - the browser's search: expressions, kinds, collections, columns and the project's media
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "BrowserSearchView.h"

#include <algorithm>
#include <limits>

#include <QAbstractScrollArea>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCursor>
#include <QDateTime>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyleHints>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "BrowserCatalog.h"
#include "BrowserResults.h"
#include "BrowserTagMenu.h"
#include "ControlRegistry.h"
#include "embed.h"
#include "Engine.h"
#include "Song.h"

namespace lmms::gui
{

namespace
{

using namespace browserresults;

//! Thumbnails one gallery view draws; the rest show their kind's icon (a thumbnail decodes the file once).
constexpr int MaxThumbnails = 60;
//! How long typing pauses before the search runs (theme 3: the list follows the field as it is typed).
constexpr int LiveSearchDelayMs = 250;

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The status line for a list just shown: how many, and whether there is more than it shows.
QString countText(const QJsonObject& result)
{
	const int shown = result.value(QStringLiteral("items")).toArray().size();
	const int matched = result.value(QStringLiteral("matched")).toInt(shown);
	if (matched > shown) { return BrowserSearchView::tr("Showing the first %1 of %2 results").arg(shown).arg(matched); }
	if (result.value(QStringLiteral("truncated")).toBool())
	{
		return BrowserSearchView::tr("Showing the first %1 results - the search stopped early, so narrow it to see the rest").arg(shown);
	}
	return shown > 0 ? BrowserSearchView::tr("Results: %1").arg(shown) : BrowserSearchView::tr("No results");
}

QPushButton* button(QWidget* parent, const QString& text, const char* command)
{
	auto* made = new QPushButton(text, parent);
	made->setProperty("controlCommand", QLatin1String(command));
	return made;
}

/*! gui-1129: a row of the search view, which wraps instead of running past the Browser panel's right
 *  edge. The panel is a side column - 280 px at the shell's default, 220 px at its floor - and the
 *  filters, the tempo/key facets and the buttons are each wider than that in one line, so a fixed
 *  horizontal row put everything past the edge where the panel clipped it away. Here a unit (a
 *  caption with the control it names, or one control) moves to the next row as a whole, and each
 *  control keeps its own size: nothing is crushed or cut off. The view's QVBoxLayout honours
 *  height-for-width, so a row that wraps simply gets taller. Wide enough, a row is the one line it was. */
class BrowserSearchRow : public QLayout
{
public:
	BrowserSearchRow() { setContentsMargins(0, 0, 0, 0); }
	~BrowserSearchRow() override
	{
		while (QLayoutItem* item = takeAt(0)) { delete item; }
	}
	BrowserSearchRow(const BrowserSearchRow&) = delete;
	BrowserSearchRow& operator=(const BrowserSearchRow&) = delete;

	//! @a widgets stay together on one row.
	void addUnit(const QList<QWidget*>& widgets);

	void addItem(QLayoutItem* item) override
	{
		m_items.append(item);
		m_units.append(1);
		invalidate();
	}
	int count() const override { return static_cast<int>(m_items.size()); }
	QLayoutItem* itemAt(int index) const override { return m_items.value(index); }
	QLayoutItem* takeAt(int index) override;
	Qt::Orientations expandingDirections() const override { return {}; }
	bool hasHeightForWidth() const override { return true; }
	int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), false); }
	QSize sizeHint() const override;
	QSize minimumSize() const override;
	void setGeometry(const QRect& rect) override
	{
		QLayout::setGeometry(rect);
		arrange(rect, true);
	}

private:
	struct Row { int firstUnit = 0; int width = 0; int height = 0; };
	//! What a control asks for: its hint, but never less than its own minimum.
	static QSize itemSize(const QLayoutItem* item) { return item->sizeHint().expandedTo(item->minimumSize()); }
	int firstItemOf(int unit) const;
	QSize unitSize(int unit) const;
	QList<Row> rows(int width) const;
	int placeUnit(int unit, int x, int y, int rowHeight) const;
	int arrange(const QRect& rect, bool apply) const;

	QList<QLayoutItem*> m_items;
	QList<int> m_units;  //!< how many items each unit holds, in order
};

void BrowserSearchRow::addUnit(const QList<QWidget*>& widgets)
{
	for (QWidget* widget : widgets)
	{
		// Native buttons and combo boxes may fix their vertical size policy; let them fill their
		// row's height instead of pinning a pixel height that breaks at another DPI.
		QSizePolicy policy = widget->sizePolicy();
		policy.setVerticalPolicy(QSizePolicy::Minimum);
		widget->setSizePolicy(policy);
		m_items.append(new QWidgetItem(widget));
	}
	m_units.append(static_cast<int>(widgets.size()));
	invalidate();
}

QLayoutItem* BrowserSearchRow::takeAt(int index)
{
	if (index < 0 || index >= m_items.size()) { return nullptr; }
	int first = 0;
	for (int unit = 0; unit < m_units.size(); first += m_units.at(unit++))
	{
		if (index >= first + m_units.at(unit)) { continue; }
		if (--m_units[unit] == 0) { m_units.removeAt(unit); }
		break;
	}
	invalidate();
	return m_items.takeAt(index);
}

int BrowserSearchRow::firstItemOf(int unit) const
{
	int first = 0;
	for (int i = 0; i < unit && i < m_units.size(); ++i) { first += m_units.at(i); }
	return first;
}

QSize BrowserSearchRow::unitSize(int unit) const
{
	QSize size(0, 0);  // not QSize(), whose -1 width would come off every unit
	for (int i = firstItemOf(unit); i < firstItemOf(unit + 1); ++i)
	{
		if (m_items.at(i)->isEmpty()) { continue; }
		const QSize item = itemSize(m_items.at(i));
		size = QSize(size.width() + (size.width() > 0 ? spacing() : 0) + item.width(),
			std::max(size.height(), item.height()));
	}
	return size;
}

QList<BrowserSearchRow::Row> BrowserSearchRow::rows(int width) const
{
	QList<Row> laid{Row{}};
	for (int unit = 0; unit < m_units.size(); ++unit)
	{
		const QSize size = unitSize(unit);
		if (size.width() <= 0) { continue; }  // every widget in it is hidden
		if (laid.constLast().width > 0 && laid.constLast().width + spacing() + size.width() > width) { laid.append(Row{unit, 0, 0}); }
		Row& row = laid.last();
		row.width += (row.width > 0 ? spacing() : 0) + size.width();
		row.height = std::max(row.height, size.height());
	}
	return laid;
}

int BrowserSearchRow::placeUnit(int unit, int x, int y, int rowHeight) const
{
	for (int i = firstItemOf(unit); i < firstItemOf(unit + 1); ++i)
	{
		if (m_items.at(i)->isEmpty()) { continue; }
		const QSize size = itemSize(m_items.at(i));
		// The whole row's height: their top edges stay aligned even when the platform gives
		// labels and buttons slightly different size hints.
		m_items.at(i)->setGeometry(QRect(x, y, size.width(), rowHeight));
		x += size.width() + spacing();
	}
	return x;
}

int BrowserSearchRow::arrange(const QRect& rect, bool apply) const
{
	const QMargins margins = contentsMargins();
	const QRect area = rect.marginsRemoved(margins);
	const QList<Row> laid = rows(area.width());
	int y = area.y();
	for (int r = 0; r < laid.size(); ++r)
	{
		const int end = r + 1 < laid.size() ? laid.at(r + 1).firstUnit : static_cast<int>(m_units.size());
		int x = area.x();
		for (int unit = laid.at(r).firstUnit; apply && unit < end; ++unit) { x = placeUnit(unit, x, y, laid.at(r).height); }
		y += laid.at(r).height + (r + 1 < laid.size() ? spacing() : 0);
	}
	return y - area.y() + margins.top() + margins.bottom();
}

QSize BrowserSearchRow::sizeHint() const
{
	const Row row = rows(std::numeric_limits<int>::max() / 2).constFirst();
	const QMargins m = contentsMargins();
	return {row.width + m.left() + m.right(), row.height + m.top() + m.bottom()};
}

QSize BrowserSearchRow::minimumSize() const
{
	QSize widest(0, 0);
	for (int unit = 0; unit < m_units.size(); ++unit) { widest = widest.expandedTo(unitSize(unit)); }
	const QMargins m = contentsMargins();
	return {widest.width() + m.left() + m.right(), widest.height() + m.top() + m.bottom()};
}

} // namespace

BrowserSearchView::BrowserSearchView(QWidget* parent) :
	SideBarWidget(tr("Search"), embed::getIconPixmap("zoom"), parent)
{
	auto* top = new BrowserSearchRow;  // gui-1129: the filters' row, which wraps
	m_search = new QLineEdit(contentParent());
	m_search->setPlaceholderText(tr("Search: kick OR snare, -loop, tag:drums, kind:audio, \"bass drum\""));
	m_search->setAccessibleName(tr("Search the library"));
	m_search->setObjectName(QStringLiteral("browserSearch"));  // the browser panel shows it as its first control
	m_search->setProperty("browserSearchHint", true);  // ... keeping this placeholder: it teaches the syntax
	m_kind = new QComboBox(contentParent());
	m_kind->setAccessibleName(tr("Kind"));
	m_kind->setObjectName(QStringLiteral("browserSearchKind"));
	for (const QString& kind : {tr("Any kind"), QStringLiteral("audio"), QStringLiteral("preset"), QStringLiteral("project"), QStringLiteral("midi")})
	{
		m_kind->addItem(kind);
	}
	m_root = new QComboBox(contentParent());
	m_root->setAccessibleName(tr("Where to look"));
	m_root->setObjectName(QStringLiteral("browserSearchRoot"));
	m_root->addItem(tr("Everywhere"), QString());
	for (const QJsonValue& root : run(QStringLiteral("browser.roots")).result.value(QStringLiteral("roots")).toArray())
	{
		m_root->addItem(root.toObject().value(QStringLiteral("label")).toString(root.toObject().value(QStringLiteral("id")).toString()),
			root.toObject().value(QStringLiteral("id")).toString());
	}
	// The category facet (0.5.0 L11, WF-007): the catalog's own categories beside kind and
	// source. "Any category" is the empty selection and restores the whole result set.
	m_category = new QComboBox(contentParent());
	m_category->setAccessibleName(tr("Category"));
	m_indexed = new QCheckBox(tr("Whole library"), contentParent());  // WF-012
	m_indexed->setObjectName(QStringLiteral("browserSearchIndexed"));
	m_indexed->setToolTip(tr("Search the library index instead of walking the folders"));
	m_indexed->setProperty("controlCommand", QStringLiteral("browser.index_query"));
	m_probe = new QCheckBox(tr("Search file metadata"), contentParent());  // R-workflow-4
	m_probe->setAccessibleName(tr("Search file metadata"));
	m_probe->setObjectName(QStringLiteral("browserSearchMetadata"));
	m_probe->setToolTip(tr("Also match what the audio files say they are: the embedded "
		"title, artist and the sample rate, channels and length (at most %1 files are "
		"opened per search)").arg(BrowserMaxProbes));
	m_probe->setProperty("controlCommand", QStringLiteral("browser.query"));
	// gui-1129: the Browser panel is a side column (280 px at the shell's default, 220 px at its
	// floor), narrower than one row of these controls. In one fixed horizontal row they ran past
	// its right edge, where it clipped them: the metadata toggle lost its caption and the buttons
	// their labels. The field takes a line of its own and the filters below it wrap, so every
	// control keeps its whole size on whichever row the panel's width gives it.
	addContentWidget(m_search);
	top->addUnit({m_kind});
	top->addUnit({m_root});
	top->addUnit({m_category});
	top->addUnit({m_indexed});
	top->addUnit({m_probe});
	addContentLayout(top);

	buildTempoKeyRow();
	buildActionRow();
	m_status = new QLabel(contentParent());
	addContentWidget(m_status);

	m_scanStatus = new QLabel(contentParent());
	m_scanStatus->setAccessibleName(tr("Library scan"));
	addContentWidget(m_scanStatus);

	m_collections = new QListWidget(contentParent());
	m_collections->setAccessibleName(tr("Collections"));
	m_collections->setMaximumHeight(90);
	m_collections->setContextMenuPolicy(Qt::CustomContextMenu);
	addContentWidget(m_collections);

	m_actions = new BrowserResultActions(this);  // theme 3: Enter loads, a click or Space previews
	connect(m_actions, &BrowserResultActions::failed, m_status, &QLabel::setText);

	m_results = new QTreeWidget(contentParent());
	m_results->setAccessibleName(tr("Results"));
	m_results->setHeaderLabels({tr("Name"), tr("Kind"), tr("Size (KB)"), tr("Modified"), tr("Tags"), tr("Uses"), tr("State")});
	m_results->setSortingEnabled(true);
	m_results->setRootIsDecorated(false);
	m_results->setSelectionMode(QAbstractItemView::ExtendedSelection);
	m_results->setContextMenuPolicy(Qt::CustomContextMenu);
	m_results->header()->setSectionResizeMode(Name, QHeaderView::Stretch);
	for (int column = Usage; column < ColumnCount; ++column) { m_results->setColumnHidden(column, true); }
	m_results->setProperty("browserResults", true);  // what the panel's search field steps through and loads from
	addContentWidget(m_results);

	m_gallery = new QListWidget(contentParent());
	m_gallery->setAccessibleName(tr("Results as thumbnails"));
	m_gallery->setViewMode(QListView::IconMode);
	m_gallery->setIconSize(QSize(160, 48));
	m_gallery->setResizeMode(QListView::Adjust);
	m_gallery->setMovement(QListView::Static);
	m_gallery->setContextMenuPolicy(Qt::CustomContextMenu);
	m_gallery->hide();
	m_gallery->setProperty("browserResults", true);
	addContentWidget(m_gallery);

	// Theme 3: the list follows the field as it is typed (one history entry per search, refined in place);
	// Return runs it at once. A changed query, kind or root stops the preview, as a new list does.
	m_live = new QTimer(this);
	m_live->setSingleShot(true);
	m_live->setInterval(LiveSearchDelayMs);
	connect(m_search, &QLineEdit::textEdited, this, [this] {
		m_actions->stopPreview();
		m_live->start();
	});
	connect(m_live, &QTimer::timeout, this, &BrowserSearchView::runLiveSearch);
	connect(m_search, &QLineEdit::returnPressed, this, [this] { search(m_liveEntry); });  // typed: refreshed in place
	connect(m_kind, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BrowserSearchView::runSearch);
	connect(m_root, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BrowserSearchView::runSearch);
	connect(m_category, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BrowserSearchView::runSearch);
	connect(m_tempoMin, QOverload<int>::of(&QSpinBox::valueChanged), this, &BrowserSearchView::runSearch);
	connect(m_tempoMax, QOverload<int>::of(&QSpinBox::valueChanged), this, &BrowserSearchView::runSearch);
	connect(m_key, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BrowserSearchView::runSearch);
	connect(m_indexed, &QCheckBox::toggled, this, &BrowserSearchView::runSearch);
	connect(m_indexed, &QCheckBox::toggled, m_root, &QWidget::setDisabled);  // the index has no roots to filter by
	connect(m_indexed, &QCheckBox::toggled, m_probe, &QWidget::setDisabled);  // the index holds no embedded metadata
	connect(m_probe, &QCheckBox::toggled, this, &BrowserSearchView::runSearch);
	connectLists();
	refreshCategories();
	refreshCollections();
	refreshIndexStatus();
}

void BrowserSearchView::buildTempoKeyRow()
{
	// 0.5.0 L11 (Q050-316.1): the tempo range and key, beside the category facet
	// and on the same measurement the command filters on (the library index's
	// import detection). 0 is "any" on each tempo side, so both at 0 is no filter
	// at all - an untouched row restores the broader results, as Any category does.
	auto* row = new BrowserSearchRow;  // gui-1129: the tempo/key row, which wraps
	auto* label = new QLabel(tr("Tempo"), contentParent());
	label->setAccessibleName(tr("Tempo"));
	m_tempoMin = new QSpinBox(contentParent());
	m_tempoMin->setAccessibleName(tr("Tempo from"));
	m_tempoMin->setObjectName(QStringLiteral("browserSearchTempoMin"));
	m_tempoMin->setRange(0, 400);
	m_tempoMin->setSpecialValueText(tr("Any"));
	m_tempoMin->setSuffix(tr(" BPM"));
	m_tempoMin->setToolTip(tr("Only the audio files whose measured tempo is at least this"));
	m_tempoMin->setProperty("controlCommand", QStringLiteral("browser.query"));
	m_tempoMax = new QSpinBox(contentParent());
	m_tempoMax->setAccessibleName(tr("Tempo to"));
	m_tempoMax->setObjectName(QStringLiteral("browserSearchTempoMax"));
	m_tempoMax->setRange(0, 400);
	m_tempoMax->setSpecialValueText(tr("Any"));
	m_tempoMax->setSuffix(tr(" BPM"));
	m_tempoMax->setToolTip(tr("Only the audio files whose measured tempo is at most this"));
	m_tempoMax->setProperty("controlCommand", QStringLiteral("browser.query"));
	auto* to = new QLabel(tr("to"), contentParent());
	m_key = new QComboBox(contentParent());
	m_key->setAccessibleName(tr("Key"));
	m_key->setObjectName(QStringLiteral("browserSearchKey"));
	m_key->setToolTip(tr("Only the audio files measured in this key (the detected root, any octave)"));
	m_key->setProperty("controlCommand", QStringLiteral("browser.query"));
	m_key->addItem(tr("Any key"), QString());
	for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
	{
		const QString name = browserKeyName(pitchClass);
		m_key->addItem(name, name);
	}
	// A caption and the bound it names stay on one row; the key filter wraps on its own so the
	// panel's 220 px floor still holds each of them whole (gui-1129).
	row->addUnit({label, m_tempoMin});
	row->addUnit({to, m_tempoMax});
	row->addUnit({m_key});
	addContentLayout(row);
}

void BrowserSearchView::buildActionRow()
{
	auto* actions = new BrowserSearchRow;  // gui-1129: the action buttons' row, which wraps
	auto* back = button(contentParent(), tr("Back"), "browser.history_go");  // WF-014
	auto* forward = button(contentParent(), tr("Forward"), "browser.history_go");
	auto* save = button(contentParent(), tr("Save as Collection..."), "browser.collection_save");
	auto* media = button(contentParent(), tr("Project Media"), "project.media_usage");
	m_unused = button(contentParent(), tr("Unused Only"), "project.media_usage");
	m_unused->setObjectName(QStringLiteral("browserMediaUnused"));
	m_unused->setCheckable(true);
	m_unused->setEnabled(false);
	m_cleanup = button(contentParent(), tr("Clean Up Selected..."), "project.media_cleanup");
	m_cleanup->setObjectName(QStringLiteral("browserMediaCleanup"));
	m_cleanup->setEnabled(false);
	auto* rescan = button(contentParent(), tr("Rescan Library"), "browser.reindex");
	auto* gallery = button(contentParent(), tr("Gallery"), "browser.thumbnail");  // WF-018
	gallery->setCheckable(true);
	for (QPushButton* each : {back, forward, save, media, m_unused, m_cleanup, rescan, gallery}) { actions->addUnit({each}); }
	addContentLayout(actions);
	connect(back, &QPushButton::clicked, this, [this] { goHistory(-1); });
	connect(forward, &QPushButton::clicked, this, [this] { goHistory(1); });
	connect(save, &QPushButton::clicked, this, &BrowserSearchView::saveCollection);
	connect(media, &QPushButton::clicked, this, &BrowserSearchView::showProjectMedia);
	connect(m_unused, &QPushButton::toggled, this, &BrowserSearchView::setShowUnused);
	connect(m_cleanup, &QPushButton::clicked, this, &BrowserSearchView::cleanupSelectedMedia);
	connect(rescan, &QPushButton::clicked, this, [this] {
		const ControlResult started = run(QStringLiteral("browser.reindex"), {{QStringLiteral("features"), true}});
		if (started.ok) { refreshIndexStatus(); }
		else { m_scanStatus->setText(started.errorMessage); }  // the scan's own line: the search's count stays
	});
	connect(gallery, &QPushButton::toggled, this, &BrowserSearchView::setGallery);
}

void BrowserSearchView::connectLists()
{
	connect(m_collections, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) { pickCollection(item->text()); });
	connect(m_collections, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { pickCollection(item->text()); });
	connect(m_collections, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
		QListWidgetItem* item = m_collections->itemAt(at);
		if (item == nullptr) { return; }
		QMenu menu(this);
		QAction* remove = menu.addAction(tr("Remove Collection"));
		remove->setProperty("controlCommand", QStringLiteral("browser.collection_remove"));
		if (menu.exec(m_collections->viewport()->mapToGlobal(at)) == remove) { removeCollection(item->text()); }
	});
	connect(m_results, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
		if (QTreeWidgetItem* item = m_results->itemAt(at))
		{
			showRowMenu(m_results, at, item->data(Name, PathRole).toString(), item->text(Kind));
		}
	});
	connect(m_gallery, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
		if (QListWidgetItem* tile = m_gallery->itemAt(at))
		{
			showRowMenu(m_gallery, at, tile->data(PathRole).toString(), tile->data(KindRole).toString());
		}
	});
	connect(m_results, &QTreeWidget::itemPressed, this, [this](QTreeWidgetItem* item) {
		if (item != nullptr) { pressRow(item->text(Kind), item->data(Name, PathRole).toString(), kindIcon(item->text(Kind))); }
	});
	connect(m_gallery, &QListWidget::itemPressed, this, [this](QListWidgetItem* tile) {
		if (tile != nullptr) { pressRow(tile->data(KindRole).toString(), tile->data(PathRole).toString(), tile->icon().pixmap(48)); }
	});
	m_actions->watch(m_results);
	m_actions->watch(m_gallery);
}

void BrowserSearchView::pressRow(const QString& kind, const QString& path, const QPixmap& icon)
{
	const bool left = QGuiApplication::mouseButtons() & Qt::LeftButton;
	const QPoint from = QCursor::pos();
	dragOut(this, kind, path, icon);
	// Theme 3: a press released where it was is a click, and a click previews the row; a drag drops the file instead.
	if (left && (QCursor::pos() - from).manhattanLength() < QApplication::startDragDistance()) { m_actions->preview(path, kind); }
}

void BrowserSearchView::pickCollection(const QString& name)
{
	// A double-click, or a style that activates on one click, emits itemClicked AND itemActivated:
	// the second within the double-click interval is the same gesture, not another history entry.
	const int gesture = QGuiApplication::styleHints()->mouseDoubleClickInterval();
	if (name == m_lastPicked && m_lastPickedAt.isValid() && m_lastPickedAt.elapsed() < gesture) { return; }
	m_lastPicked = name;
	m_lastPickedAt.start();
	runCollection(name);
}

QJsonObject BrowserSearchView::queryArgs() const
{
	QJsonObject args{{QStringLiteral("text"), m_search->text()}, {QStringLiteral("limit"), 500}};
	if (m_kind->currentIndex() > 0) { args.insert(QStringLiteral("kind"), m_kind->currentText()); }
	// The category facet (0.5.0 L11, WF-007): index 0 is "Any category" and sends nothing,
	// so an unselected facet restores the full result set in both query modes.
	if (m_category->currentIndex() > 0) { args.insert(QStringLiteral("category"), m_category->currentData().toString()); }
	// The tempo/key facets (0.5.0 L11, Q050-316.1): 0 on a tempo side is open, so an
	// untouched row sends nothing; both query modes filter on the same measurement, so
	// a filtered Whole library search answers the files the walking one does.
	if (m_tempoMin->value() > 0) { args.insert(QStringLiteral("tempo_min"), m_tempoMin->value()); }
	if (m_tempoMax->value() > 0) { args.insert(QStringLiteral("tempo_max"), m_tempoMax->value()); }
	if (m_key->currentIndex() > 0) { args.insert(QStringLiteral("key"), m_key->currentData().toString()); }
	if (!m_indexed->isChecked() && !m_root->currentData().toString().isEmpty())
	{
		args.insert(QStringLiteral("root"), m_root->currentData().toString());
	}
	// The index holds no embedded metadata, and browser.index_query takes no 'probe':
	// the flag rides the walking query only (R-workflow-4).
	if (m_probe->isChecked() && !m_indexed->isChecked()) { args.insert(QStringLiteral("probe"), true); }
	return args;
}

void BrowserSearchView::browse(const QString& command, const QJsonObject& args, const QString& label, bool live)
{
	// A live search refines the live search before it in place: one history entry, not one per pause in typing.
	const bool replace = live && m_liveEntry;
	m_live->stop();
	const ControlResult shown = run(QStringLiteral("browser.browse"), {{QStringLiteral("command"), command}, {QStringLiteral("args"), args},
		{QStringLiteral("label"), label}, {QStringLiteral("replace"), replace}});
	showBrowsed(shown);
	if (shown.ok) { m_liveEntry = live; }
}

void BrowserSearchView::showBrowsed(const ControlResult& shown)
{
	if (!shown.ok)
	{
		m_status->setText(shown.errorMessage);  // the list on show stays: a failed one replaces nothing
		return;
	}
	m_showingMedia = false;
	m_liveEntry = false;  // a list shown from the history is no longer the one being typed
	if (m_unused != nullptr) { m_unused->setEnabled(false); }
	if (m_cleanup != nullptr) { m_cleanup->setEnabled(false); }
	showMediaColumns(false);
	showItems(shown.result.value(QStringLiteral("items")).toArray());
	m_status->setText(countText(shown.result));
	restoreQuery(shown.result.value(QStringLiteral("entry")).toObject());
}

void BrowserSearchView::restoreQuery(const QJsonObject& entry)
{
	const QString command = entry.value(QStringLiteral("command")).toString();
	const bool indexed = command == QLatin1String("browser.index_query");
	if (!indexed && command != QLatin1String("browser.query")) { return; }  // a collection or similar sounds: no search of its own
	const QJsonObject args = entry.value(QStringLiteral("args")).toObject();
	// shown already: no search again. The tempo/key facets are blocked too, so a
	// history step back on a filtered search puts the row where it was without
	// running the query a second time.
	const QSignalBlocker kind(m_kind), root(m_root), category(m_category), index(m_indexed), probe(m_probe);
	const QSignalBlocker tempoMin(m_tempoMin), tempoMax(m_tempoMax), key(m_key);
	// The same text is left alone, so a live search never moves the cursor of the field being typed in.
	if (m_search->text() != args.value(QStringLiteral("text")).toString()) { m_search->setText(args.value(QStringLiteral("text")).toString()); }
	m_kind->setCurrentIndex(std::max(0, m_kind->findText(args.value(QStringLiteral("kind")).toString())));
	m_root->setCurrentIndex(std::max(0, m_root->findData(args.value(QStringLiteral("root")).toString())));
	// A history entry can name a category the vocabulary gained (or lost) since it ran: the
	// entry's own value is re-selected by data, absent from the list becoming "Any category".
	m_category->setCurrentIndex(std::max(0, m_category->findData(args.value(QStringLiteral("category")).toString())));
	// The same for the key: an entry's key is re-selected by name, absent becoming "Any key".
	m_key->setCurrentIndex(std::max(0, m_key->findData(args.value(QStringLiteral("key")).toString())));
	// A tempo side the entry did not carry is 0 = open, which is what an entry saved by
	// an older build (no facet) restores to.
	m_tempoMin->setValue(args.value(QStringLiteral("tempo_min")).toInt(0));
	m_tempoMax->setValue(args.value(QStringLiteral("tempo_max")).toInt(0));
	m_indexed->setChecked(indexed);
	m_probe->setChecked(!indexed && args.value(QStringLiteral("probe")).toBool());
	m_root->setDisabled(indexed);
	m_probe->setDisabled(indexed);
}

void BrowserSearchView::search(bool live)
{
	browse(m_indexed->isChecked() ? QStringLiteral("browser.index_query") : QStringLiteral("browser.query"), queryArgs(), m_search->text(), live);
}

void BrowserSearchView::runSearch() { search(false); }

void BrowserSearchView::runLiveSearch() { search(true); }

void BrowserSearchView::settleSearch()
{
	if (m_live->isActive()) { runLiveSearch(); }
}

void BrowserSearchView::runCollection(const QString& name)
{
	browse(QStringLiteral("browser.collection_run"), {{QStringLiteral("name"), name}, {QStringLiteral("limit"), 500}}, name);
}

void BrowserSearchView::findSimilar(const QString& path)
{
	browse(QStringLiteral("browser.similar"), {{QStringLiteral("path"), path}, {QStringLiteral("limit"), 50}},
		tr("Like %1").arg(QFileInfo(path).fileName()));
}

void BrowserSearchView::goHistory(int step)
{
	showBrowsed(run(QStringLiteral("browser.history_go"), {{QStringLiteral("step"), step}}));
}

void BrowserSearchView::showItems(const QJsonArray& items)
{
	m_items = items;
	m_actions->stopPreview();  // theme 3: a new list (query, location, history) stops the preview
	m_results->setSortingEnabled(false);
	m_results->clear();
	for (const QJsonValue& item : items) { m_results->addTopLevelItem(rowOf(item.toObject())); }
	m_results->setSortingEnabled(true);
	if (!m_gallery->isHidden()) { fillGallery(items); }  // the gallery mode, shown or not
}

void BrowserSearchView::fillGallery(const QJsonArray& items)
{
	m_gallery->clear();
	int thumbnails = 0;
	for (const QJsonValue& value : items)
	{
		const bool audio = value.toObject().value(QStringLiteral("kind")).toString() == QLatin1String("audio");
		m_gallery->addItem(tileOf(value.toObject(), audio && thumbnails < MaxThumbnails));
		thumbnails += audio ? 1 : 0;
	}
}

void BrowserSearchView::setGallery(bool on)
{
	m_results->setVisible(!on);
	m_gallery->setVisible(on);
	if (on) { fillGallery(m_items); }
}

int BrowserSearchView::resultCount() const { return m_results->topLevelItemCount(); }

QString BrowserSearchView::statusText() const { return m_status->text(); }

QString BrowserSearchView::scanStatusText() const { return m_scanStatus == nullptr ? QString() : m_scanStatus->text(); }

void BrowserSearchView::refreshCollections()
{
	m_collections->clear();
	for (const QJsonValue& value : run(QStringLiteral("browser.collections")).result.value(QStringLiteral("collections")).toArray())
	{
		m_collections->addItem(value.toObject().value(QStringLiteral("name")).toString());
	}
	m_collections->setVisible(m_collections->count() > 0);
}

void BrowserSearchView::refreshCategories()
{
	// The vocabulary is what the catalog carries now (browser.categories reads the store):
	// a category a file was given since the last look appears here, and one no file carries
	// any more disappears. The selection follows by value, so a surviving choice is kept.
	const QString selected = m_category->currentData().toString();
	const QSignalBlocker block(m_category);  // repopulating must not re-run the search it feeds
	m_category->clear();
	m_category->addItem(tr("Any category"), QString());
	for (const QJsonValue& value : run(QStringLiteral("browser.categories")).result.value(QStringLiteral("categories")).toArray())
	{
		const QString category = value.toObject().value(QStringLiteral("category")).toString();
		m_category->addItem(category, category);
	}
	m_category->setCurrentIndex(std::max(0, m_category->findData(selected)));
}

void BrowserSearchView::refreshIndexStatus()
{
	// The scan's progress has its own line: the status line belongs to the search (its count, or why it
	// failed), and a poll must never hide that behind the scan's message.
	const QJsonObject status = run(QStringLiteral("browser.index_status")).result;
	const int entries = status.value(QStringLiteral("entries")).toInt();
	if (status.value(QStringLiteral("running")).toBool())
	{
		m_scanStatus->setText(tr("Scanning the library: %1 files, %2 measured").arg(status.value(QStringLiteral("scanned")).toInt())
			.arg(status.value(QStringLiteral("analysed")).toInt()));
		QTimer::singleShot(1000, this, &BrowserSearchView::refreshIndexStatus);
		return;
	}
	const QDateTime built = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(status.value(QStringLiteral("built_ms")).toDouble()));
	m_scanStatus->setText(entries > 0 ? tr("Library index: %1 files, built %2").arg(entries).arg(built.toString(Qt::ISODate))
		: tr("No library index yet - Rescan Library builds it"));
}

void BrowserSearchView::saveCollection()
{
	bool ok = false;
	const QString name = QInputDialog::getText(this, tr("Save as Collection"), tr("Name:"), QLineEdit::Normal, m_search->text(), &ok);
	if (!ok || name.trimmed().isEmpty()) { return; }
	QJsonObject args = queryArgs();
	args.remove(QStringLiteral("limit"));
	args.remove(QStringLiteral("probe"));  // collection_save stores the query text, not the probe switch
	args.insert(QStringLiteral("name"), name.trimmed());
	const ControlResult saved = run(QStringLiteral("browser.collection_save"), args);
	if (!saved.ok) { m_status->setText(saved.errorMessage); }
	refreshCollections();
}

void BrowserSearchView::removeCollection(const QString& name)
{
	const ControlResult removed = run(QStringLiteral("browser.collection_remove"), {{QStringLiteral("name"), name}});
	if (!removed.ok) { m_status->setText(removed.errorMessage); }
	refreshCollections();  // the list shows what the store holds: a refused removal leaves its collection listed
}

} // namespace lmms::gui
