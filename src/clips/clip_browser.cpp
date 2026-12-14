#include "clips/clip_browser.h"
#include "clips/screenshot_browser.h"
#include <QTabBar>
#include <QStackedWidget>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include "clips/trim_slider.h"
#include "clips/clip_repair.h"
#include "clips/decode_errors.h"
#include "clips/video_info.h"

#include <QAudioOutput>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QSettings>
#include <QCryptographicHash>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QAudioSink>
#include <QBuffer>
#include <cmath>
#include <numbers>
#include <QTableWidget>
#include <QHeaderView>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QGroupBox>
#include <QGridLayout>
#include <QLineEdit>
#include <QMap>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMediaPlayer>
#include <QMediaMetaData>
#include <QMessageBox>
#include <QProgressBar>
#include <QProxyStyle>
#include <QPushButton>
#include <QSlider>
#include <QStandardPaths>
#include <QStyle>
#include <QTime>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVideoWidget>
#include <QVideoSink>
#include <QVideoFrame>
#include <QTemporaryFile>

namespace {

using Encoder = ClipRepair::Encoder;
using Quality = ClipRepair::Quality;

const QString historyKey = "Export/HistoryV1";

void playExportSound(QObject* parent)
{
    // A quick pitch jump followed by a damped wobble.
    constexpr int rate = 48000;
    constexpr int frames = rate / 2;
    QAudioFormat format;
    format.setSampleRate(rate);
    format.setChannelCount(2);
    format.setSampleFormat(QAudioFormat::Int16);
    auto* sink = new QAudioSink(format, parent);
    auto* buffer = new QBuffer(sink);
    QByteArray pcm;
    pcm.reserve(frames * format.bytesPerFrame());
    double phase = 0;
    constexpr double tau = 2 * std::numbers::pi;
    for (int i = 0; i < frames; ++i) {
        const double t = double(i) / rate;
        const double pitch = 510 - 325 * std::exp(-25 * t)
                           + 155 * std::sin(tau * 7 * t) * std::exp(-7 * t);
        phase += tau * pitch / rate;
        const double envelope = std::min(1.0, 160 * t) * std::exp(-9 * t) * (1 - 2 * t);
        const auto sample = qint16(9200 * envelope * (std::sin(phase) + 0.2 * std::sin(2 * phase)));
        const qint16 stereo[] = {sample, sample};
        pcm.append(reinterpret_cast<const char*>(stereo), sizeof stereo);
    }
    buffer->setData(pcm);
    buffer->open(QIODevice::ReadOnly);
    sink->start(buffer);
    QTimer::singleShot(2000, sink, &QObject::deleteLater);
}

QString savedExportTime(const QFileInfo& file)
{
    const auto embedded = ClipRepair::readExportTime(file.absoluteFilePath());
    if (!embedded.isEmpty())
        return embedded;
    const auto history = QSettings("Framewatch", "Framewatch").value(historyKey).toList();
    for (const auto& record : history) {
        const auto entry = record.toMap();
        if (entry.value("Saved file").toString() == file.absoluteFilePath())
            return entry.value("Export time").toString();
    }
    return {};
}

void showHistory(QWidget* parent)
{
    QSettings settings("Framewatch", "Framewatch");
    const auto history = settings.value(historyKey).toList();
    if (history.isEmpty()) {
        QMessageBox::information(parent, "Export History", "Save a video or clip to start comparing exports.");
        return;
    }
    QDialog dialog(parent);
    dialog.setWindowTitle("Export History");
    dialog.resize(940, 640);
    auto* layout = new QVBoxLayout(&dialog);
    auto* hint = new QLabel("Newest first. Bold values differ from the newest export. "
                            "Average data rate includes audio and container overhead. Time includes verification when enabled.");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    const QStringList fields{"Source", "Range (seconds)", "Export time", "File size", "Average data rate",
                             "Encoder choice", "Actual encoder", "Quality", "FFmpeg preset", "Rate control",
                             "Target video", "Maximum video", "AAC per track", "Verification", "Saved file"};
    auto* table = new QTableWidget(fields.size(), history.size());
    table->setVerticalHeaderLabels(fields);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setDefaultSectionSize(240);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    const auto latest = history.first().toMap();
    for (int col = 0; col < history.size(); ++col) {
        const auto entry = history.at(col).toMap();
        table->setHorizontalHeaderItem(col, new QTableWidgetItem(entry.value("Date").toString()));
        for (int row = 0; row < fields.size(); ++row) {
            const auto& field = fields.at(row);
            const auto value = entry.value(field).toString();
            auto* cell = new QTableWidgetItem(field == "Source" || field == "Saved file"
                                              ? QFileInfo(value).fileName() : value);
            cell->setToolTip(value);
            if (value != latest.value(field).toString()) {
                auto font = table->font();
                font.setBold(true);
                cell->setFont(font);
            }
            table->setItem(row, col, cell);
        }
    }
    layout->addWidget(table);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* clear = buttons->addButton("Clear History", QDialogButtonBox::DestructiveRole);
    QObject::connect(clear, &QPushButton::clicked, &dialog, [&] {
        if (QMessageBox::question(&dialog, "Clear Export History", "Remove all export records? Your files will stay in place.",
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
            settings.remove(historyKey);
            dialog.accept();
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

ClipBitrates savedRates(bool includeInactive = false)
{
    QSettings settings("Framewatch", "Framewatch");
    ClipBitrates rates;
    if (includeInactive || settings.value("Export/UseBitrate", false).toBool()) {
        rates.videoKbps = settings.value("Export/VideoKbps", 12000).toInt();
        rates.peakKbps = settings.value("Export/PeakKbps", 20000).toInt();
    }
    rates.audioKbps = settings.value("Export/AudioKbps", 192).toInt();
    return rates;
}

Quality savedQuality()
{
    const int value = QSettings("Framewatch", "Framewatch").value("Export/Quality", 0).toInt();
    return value == int(Quality::Fastest) || value == int(Quality::Best) ? Quality(value) : Quality::Balanced;
}

Encoder savedEncoder()
{
    const int value = QSettings("Framewatch", "Framewatch").value("Export/Encoder", 0).toInt();
    return value >= int(Encoder::Auto) && value <= int(Encoder::NvidiaHevc) ? Encoder(value) : Encoder::Auto;
}

bool verifyExports()
{
    return QSettings("Framewatch", "Framewatch").value("Export/Verify", false).toBool();
}

QString defaultFolder(const QString& name)
{
    const auto videos = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    return videos.isEmpty() ? QString() : QDir(videos).filePath("Framewatch/" + name);
}

QString configuredFolder(const QString& name)
{
    return QSettings("Framewatch", "Framewatch").value("Folders/" + name).toString();
}

QString outputFolder(const QString& name)
{
    const auto path = configuredFolder(name);
    if (!path.isEmpty())
        return path;
    return name == "Videos" ? defaultFolder("Clips") : defaultFolder(name);
}

// Each list item stores hidden extra data in "roles".
constexpr int PathRole       = Qt::UserRole;
constexpr int ResolutionRole = Qt::UserRole + 1;
constexpr int SizeRole       = Qt::UserRole + 2;
constexpr int CorruptedRole  = Qt::UserRole + 3;   // why it's broken; empty = clip is fine
constexpr int SavedRole = Qt::UserRole + 4;
constexpr int RatingRole = Qt::UserRole + 5;
constexpr int RatingKeyRole = Qt::UserRole + 6;

QString ratingKey(const QFileInfo& file)
{
    // Avoid reusing a rating when a new recording replaces an old one.
    const auto identity = file.absoluteFilePath().toCaseFolded() + "|" + QString::number(file.size())
                        + "|" + QString::number(file.lastModified().toMSecsSinceEpoch());
    return "Ratings/" + QString::fromLatin1(QCryptographicHash::hash(
        identity.toUtf8(), QCryptographicHash::Sha256).toHex());
}

void displayRating(QListWidgetItem* item, int stars)
{
    const QFileInfo file(item->data(PathRole).toString());
    const auto prefix = stars ? QString::number(stars) + QStringLiteral("\u2605  ") : QString();
    item->setData(RatingRole, stars);
    item->setText(prefix + file.dir().dirName() + "  |  " + file.fileName());
}
enum Section { Videos, SavedClips, Screenshots };

bool isExport(const QFileInfo& file)
{
    static const QRegularExpression pattern(R"(_[0-9]+-[0-9]+ms(?:_[0-9]+)?\.mp4$)",
                                            QRegularExpression::CaseInsensitiveOption);
    return pattern.match(file.fileName()).hasMatch();
}

QFileInfoList screenshots()
{
    static const QRegularExpression pattern(R"(_[0-9]+ms_[A-Za-z0-9]+\.png$)",
                                            QRegularExpression::CaseInsensitiveOption);
    QFileInfoList files;
    QSet<QString> seen;
    for (const auto& folder : {outputFolder("Screenshots"), defaultFolder("Screenshots")}) {
        if (folder.isEmpty() || seen.contains(folder.toCaseFolded()))
            continue;
        seen.insert(folder.toCaseFolded());
        for (const auto& file : QDir(folder).entryInfoList({"*.png"}, QDir::Files))
            if (pattern.match(file.fileName()).hasMatch())
                files.append(file);
    }
    std::sort(files.begin(), files.end(), [](const QFileInfo& a, const QFileInfo& b) {
        return a.lastModified() > b.lastModified();
    });
    return files;
}

bool canRepair(const QListWidgetItem* item)
{
    return item && item->isSelected() && !item->isHidden()
           && !item->data(CorruptedRole).toString().isEmpty()
           && item->data(SizeRole).toLongLong() > 0;
}

// How many FFmpeg errors while playing before a clip counts as damaged.
// Tested on real clips: healthy ones log 4 errors once at startup (Qt checking
// for hardware encoders), a damaged one logged 818 in its first 4 seconds.
constexpr int ErrorsBeforeFlagging = 20;

QString formatSize(qint64 bytes)
{
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

// Milliseconds -> "3:42", or "1:03:42" for an hour or more
QString formatTime(qint64 ms)
{
    return QTime(0, 0).addMSecs(int(ms)).toString(ms >= 3600000 ? "h:mm:ss" : "m:ss");
}

// A left click should jump to the clicked time, just like a video player.
class SeekStyle final : public QProxyStyle
{
public:
    int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget,
                  QStyleHintReturn* data) const override
    {
        if (hint == SH_Slider_AbsoluteSetButtons)
            return Qt::LeftButton;
        return QProxyStyle::styleHint(hint, option, widget, data);
    }
};

} // namespace


ClipBrowser::ClipBrowser(QWidget* parent)
    : QWidget(parent)
{
    auto* root = new QVBoxLayout(this);
    auto* header = new QHBoxLayout;
    root->addLayout(header);
    m_tabs = new QTabBar;
    m_tabs->addTab("Videos");
    m_tabs->addTab("Saved Clips");
    m_tabs->addTab("Screenshots");
    header->addWidget(m_tabs);
    header->addStretch();
    auto* settings = new QPushButton("Settings");
    header->addWidget(settings);
    connect(settings, &QPushButton::clicked, this, &ClipBrowser::exportSettings);
    auto* pages = new QStackedWidget;
    root->addWidget(pages, 1);
    auto* editor = new QWidget;
    pages->addWidget(editor);
    auto* layout = new QHBoxLayout(editor);

    // ---- Left side: filter buttons, clip list, totals ----
    auto* leftSide = new QVBoxLayout;
    layout->addLayout(leftSide, 1);

    auto* filterRow = new QHBoxLayout;
    leftSide->addLayout(filterRow);

    // Each button's id is the frame height it keeps (0 = keep everything)
    auto* filters = new QButtonGroup(this);
    filters->addButton(new QPushButton("All"), 0);
    filters->addButton(new QPushButton("1080p"), 1080);
    filters->addButton(new QPushButton("4K"), 2160);
    for (QAbstractButton* button : filters->buttons()) {
        button->setCheckable(true);
        button->setFocusPolicy(Qt::NoFocus);
        filterRow->addWidget(button);
    }
    filters->button(0)->setChecked(true);

    m_ratingFilter = new QComboBox;
    m_ratingFilter->setAccessibleName("Filter by rating");
    m_ratingFilter->addItem("All ratings", -1);
    m_ratingFilter->addItem("Unrated", 0);
    for (int n = 5; n >= 1; --n)
        m_ratingFilter->addItem(QString(n, QChar(0x2605)) + (n == 1 ? "   1 star" : QString("   %1 stars").arg(n)), n);
    leftSide->addWidget(m_ratingFilter);
    connect(m_ratingFilter, &QComboBox::currentIndexChanged, this, [this] { showOnly(m_filterHeight); });

    m_clipList = new QListWidget;
    leftSide->addWidget(m_clipList);

    m_totals = new QLabel;
    leftSide->addWidget(m_totals);

    // ---- Right side: video, clip details, timeline, controls ----
    auto* rightSide = new QVBoxLayout;
    layout->addLayout(rightSide, 3);

    auto* video = new QVideoWidget;
    rightSide->addWidget(video, 1);

    // Red warning banner, only visible when the selected clip is corrupted
    m_warning = new QLabel;
    m_warning->setWordWrap(true);
    m_warning->setStyleSheet("background-color: #b3261e; color: white; font-weight: bold;"
                             "padding: 8px; border-radius: 4px;");
    m_warning->hide();
    rightSide->addWidget(m_warning);

    m_info = new QLabel("Select a clip");
    m_info->setTextFormat(Qt::PlainText);
    m_info->setWordWrap(true);
    rightSide->addWidget(m_info);

    auto* ratingRow = new QHBoxLayout;
    ratingRow->setSpacing(3);
    ratingRow->addWidget(new QLabel("My rating"));
    for (int i = 0; i < 5; ++i) {
        auto* star = m_stars[i] = new QPushButton;
        star->setFixedSize(32, 30);
        star->setCheckable(true);
        star->setStyleSheet("QPushButton { border: none; font-size: 22px; }"
                            "QPushButton:checked { color: #df9611; }"
                            "QPushButton:hover, QPushButton:focus { border: 1px solid #df9611; }");
        star->setAccessibleName(i == 0 ? "Rate 1 star" : QString("Rate %1 stars").arg(i + 1));
        star->setToolTip(star->accessibleName());
        ratingRow->addWidget(star);
        connect(star, &QPushButton::clicked, this, [this, i] { rateSelected(i + 1); });
    }
    m_clearRating = new QPushButton("Clear rating");
    ratingRow->addWidget(m_clearRating);
    ratingRow->addStretch();
    connect(m_clearRating, &QPushButton::clicked, this, [this] { rateSelected(0); });
    rightSide->addLayout(ratingRow);

    m_player = new QMediaPlayer(this);
    auto* audio = new QAudioOutput(this);
    m_player->setVideoOutput(video);
    m_player->setAudioOutput(audio);

    rightSide->addLayout(createTimeline());

    m_trim = new TrimSlider;
    rightSide->addWidget(m_trim);
    m_trim->preview = [this](qint64 ms) {
        if (m_player->playbackState() != QMediaPlayer::PausedState)
            m_player->pause();
        m_player->setPosition(ms);
        updateClipActions();
    };
    auto* editing = new QHBoxLayout;
    rightSide->addLayout(editing);
    m_range = new QLabel;
    editing->addWidget(m_range, 1);
    m_export = new QPushButton("Save Clip");
    m_frame = new QPushButton("Save Frame");
    editing->addWidget(m_export);
    editing->addWidget(m_frame);
    connect(m_export, &QPushButton::clicked, this, [this] { runAction(Action::Export); });
    connect(m_frame, &QPushButton::clicked, this, &ClipBrowser::saveFrame);

    // Play/Pause stretches to fill the space left by the clip actions.
    auto* controls = new QHBoxLayout;
    rightSide->addLayout(controls);

    m_playPause = new QPushButton("Play");
    m_playPause->setFocusPolicy(Qt::NoFocus);
    controls->addWidget(m_playPause, 1);

    m_check = new QPushButton("Check Recovery");
    controls->addWidget(m_check);
    m_repair = new QPushButton("Repair Clip");
    m_repair->setFocusPolicy(Qt::TabFocus);
    m_repair->setToolTip("Recover a playable copy without changing the original");
    controls->addWidget(m_repair);

    m_delete = new QPushButton(style()->standardIcon(QStyle::SP_TrashIcon), "Delete");
    m_delete->setFocusPolicy(Qt::NoFocus);
    m_delete->setEnabled(false);   // greyed out until a clip is selected
    controls->addWidget(m_delete);

    // ---- Connections: signal -> the member function that handles it ----
    connect(m_clipList, &QListWidget::currentItemChanged, this, &ClipBrowser::playClip);
    connect(filters, &QButtonGroup::idClicked, this, &ClipBrowser::showOnly);
    connect(m_playPause, &QPushButton::clicked, this, &ClipBrowser::togglePlayPause);
    connect(m_check, &QPushButton::clicked, this, [this] { runAction(Action::Check); });
    connect(m_repair, &QPushButton::clicked, this, [this] { runAction(Action::Repair); });
    connect(m_player, &QMediaPlayer::durationChanged, this, &ClipBrowser::updateClipActions);
    connect(m_player, &QMediaPlayer::seekableChanged, this, &ClipBrowser::updateClipActions);
    connect(m_delete, &QPushButton::clicked, this, &ClipBrowser::deleteClip);

    connect(m_clipList, &QListWidget::currentItemChanged, this, &ClipBrowser::updateClipActions);
    connect(m_clipList, &QListWidget::itemSelectionChanged, this, &ClipBrowser::updateClipActions);

    connect(m_player, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState state) {
        m_playPause->setText(state == QMediaPlayer::PlayingState ? "Pause" : "Play");
    });

    // The player couldn't open or decode the clip: flag it as corrupted
    connect(m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString& errorString) {
        QListWidgetItem* item = m_clipList->currentItem();
        // Only blame the clip if it's still the one the player was loading
        if (!item || item->data(PathRole).toString() != m_player->source().toLocalFile())
            return;
        flagWhilePlaying(item, "This video can't be played: " + errorString);
    });

    // The player keeps going through damaged data without reporting an error,
    // so count FFmpeg's decoding errors ourselves and check them twice a second
    DecodeErrors::install();
    auto* errorCheck = new QTimer(this);
    connect(errorCheck, &QTimer::timeout, this, &ClipBrowser::checkDecodeErrors);
    errorCheck->start(500);

    scanVideosFolder();
    scanExports();
    m_screenshots = new ScreenshotBrowser;
    pages->addWidget(m_screenshots);
    connect(m_tabs, &QTabBar::currentChanged, this, [this, pages, editor, filters](int index) {
        if (m_player->isPlaying())
            m_player->pause();
        if (index == Screenshots) {
            pages->setCurrentWidget(m_screenshots);
            m_screenshots->setFiles(screenshots());
            return;
        }
        pages->setCurrentWidget(editor);
        if (m_saved == (index == SavedClips))
            return;
        m_saved = index == SavedClips;
        m_player->setSource({});
        m_clipList->setCurrentItem(nullptr);
        updateWarning(nullptr);
        filters->button(0)->setChecked(true);
        m_ratingFilter->setCurrentIndex(0);
        m_info->setText(m_saved ? "Select a saved clip" : "Select a video");
        showOnly(0);
    });
}

void ClipBrowser::scanVideosFolder()
{
    // C:\Users\<you>\Videos - QStandardPaths finds it for whoever runs the app
    const QString videosDir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);

    QDirIterator it(videosDir,
                    {"*.mp4", "*.mkv", "*.mov", "*.webm"},
                    QDir::Files,
                    QDirIterator::Subdirectories);

    while (it.hasNext()) {
        const auto file = it.nextFileInfo();
        addClip(file, isExport(file));
    }
}

void ClipBrowser::scanExports()
{
    QSet<QString> known;
    for (int i = 0; i < m_clipList->count(); ++i)
        known.insert(m_clipList->item(i)->data(PathRole).toString().toCaseFolded());
    for (const auto& folder : {outputFolder("Clips"), outputFolder("Videos"), defaultFolder("Clips")}) {
        if (folder.isEmpty())
            continue;
        for (const auto& file : QDir(folder).entryInfoList({"*.mp4"}, QDir::Files)) {
            const auto key = file.absoluteFilePath().toCaseFolded();
            if (isExport(file) && !known.contains(key)) {
                addClip(file, true);
                known.insert(key);
            }
        }
    }
    m_clipList->sortItems();
    showOnly(m_filterHeight);
}

QListWidgetItem* ClipBrowser::addClip(const QFileInfo& file, bool saved)
{
    auto* item = new QListWidgetItem;
    item->setData(PathRole, file.absoluteFilePath());
    const auto key = ratingKey(file);
    item->setData(RatingKeyRole, key);
    displayRating(item, qBound(0, QSettings("Framewatch", "Framewatch").value(key, 0).toInt(), 5));
    item->setData(SavedRole, saved);
    item->setData(ResolutionRole, videoResolution(file.absoluteFilePath()));
    item->setData(SizeRole, file.size());
    m_clipList->addItem(item);
    setClipWarning(item, m_statusStore.corruptionReason(file));
    return item;
}

void ClipBrowser::showOnly(int height)
{
    m_filterHeight = height;
    const int rating = m_ratingFilter->currentData().toInt();
    for (int i = 0; i < m_clipList->count(); ++i) {
        QListWidgetItem* item = m_clipList->item(i);
        const int clipHeight = item->data(ResolutionRole).toSize().height();
        item->setHidden(item->data(SavedRole).toBool() != m_saved || (height != 0 && clipHeight != height)
                        || (rating >= 0 && item->data(RatingRole).toInt() != rating));
    }
    if (auto* current = m_clipList->currentItem(); current && current->isHidden()) {
        m_player->setSource({});
        m_clipList->setCurrentItem(nullptr);
        updateWarning(nullptr);
        m_info->setText(m_saved ? "Select a saved clip" : "Select a video");
    }
    updateClipActions();
    updateTotals();
}

// Count the clips that are showing and add up how much space they take
void ClipBrowser::updateTotals()
{
    int shown = 0;
    int total = 0;
    qint64 bytes = 0;
    for (int i = 0; i < m_clipList->count(); ++i) {
        QListWidgetItem* item = m_clipList->item(i);
        if (item->data(SavedRole).toBool() != m_saved) continue;
        ++total;
        if (item->isHidden()) continue;
        ++shown;
        bytes += item->data(SizeRole).toLongLong();
    }
    m_totals->setText(QString("%1 of %2 %3  |  %4")
                          .arg(shown).arg(total).arg(m_saved ? "clips" : "videos", formatSize(bytes)));
    if (!total)
        m_info->setText(m_saved ? "Use Save Clip or Save Video to add a saved clip." : "No videos found.");
}

void ClipBrowser::playClip(QListWidgetItem* item)
{
    m_trim->setDuration(0);
    if (!item) return;

    const QFileInfo file(item->data(PathRole).toString());
    const QSize resolution = item->data(ResolutionRole).toSize();
    const auto time = item->data(SavedRole).toBool() ? savedExportTime(file) : QString();
    m_info->setText(file.fileName() + "   |   "
                    + QString("%1 x %2").arg(resolution.width()).arg(resolution.height()) + "   |   "
                    + formatSize(file.size()) + "   |   "
                    + file.lastModified().toString("yyyy-MM-dd hh:mm")
                    + (time.isEmpty() ? QString() : "   |   Exported in " + time));
    updateWarning(item);

    // Start counting decoding errors from zero for this clip
    DecodeErrors::reset();
    m_firstErrorAt = -1;

    m_player->setSource(QUrl::fromLocalFile(file.absoluteFilePath()));
    m_player->play();
}

// Runs twice a second: has FFmpeg hit enough errors to call this clip damaged?
void ClipBrowser::checkDecodeErrors()
{
    QListWidgetItem* item = m_clipList->currentItem();
    if (!item || !item->data(CorruptedRole).toString().isEmpty())
        return;   // nothing selected, or it's already flagged

    const int errors = DecodeErrors::count();
    if (errors == 0)
        return;

    if (m_firstErrorAt < 0)
        m_firstErrorAt = m_player->position();   // roughly where the damage starts

    if (errors < ErrorsBeforeFlagging)
        return;

    flagWhilePlaying(item, QString("Damaged video data around %1: the decoder reported %2 errors "
                                   "(missing or broken frames).")
                               .arg(formatTime(m_firstErrorAt)).arg(errors));
}

// A problem found while playing: show it now, and save it to clip_status.json
// so the clip is flagged next time without having to play it again
void ClipBrowser::flagWhilePlaying(QListWidgetItem* item, const QString& reason)
{
    setClipWarning(item, reason);
    updateWarning(item);
    m_statusStore.markCorrupted(QFileInfo(item->data(PathRole).toString()), reason);
}

// Without a saved playback error, show only problems found by the folder scan.
void ClipBrowser::setClipWarning(QListWidgetItem* item, QString reason)
{
    if (reason.isEmpty() && item->data(SizeRole).toLongLong() == 0)
        reason = "This file is empty (0 bytes). The recording probably failed.";
    else if (reason.isEmpty() && item->data(ResolutionRole).toSize().isEmpty())
        reason = "Windows can't read this video's details. It may be incomplete or corrupted.";

    if (reason == item->data(CorruptedRole).toString())
        return;

    item->setData(CorruptedRole, reason);
    item->setIcon(reason.isEmpty() ? QIcon() : style()->standardIcon(QStyle::SP_MessageBoxWarning));
    item->setToolTip(reason);   // shows when you hover over the clip
}

void ClipBrowser::clearSavedData()
{
    if (!m_statusStore.hasSavedData()) {
        QMessageBox::information(this, "Clear Saved Data", "There is no saved clip history to clear.");
        return;
    }

    QMessageBox confirm(QMessageBox::Question, "Clear Saved Data",
                        "Clear all saved clip error history for this Windows user?",
                        QMessageBox::Cancel, this);
    confirm.setInformativeText("Your videos will stay untouched. Framewatch can save new errors during playback.");
    auto* clear = confirm.addButton("Clear Saved Data", QMessageBox::DestructiveRole);
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.exec();
    if (confirm.clickedButton() != clear)
        return;

    if (!m_statusStore.clear()) {
        QMessageBox::warning(this, "Clear Saved Data",
                             "Couldn't remove clip_status.json. Check file permissions and try again.");
        return;
    }

    // Forget earlier decode errors without interrupting playback or changing the selection.
    DecodeErrors::reset();
    m_firstErrorAt = -1;
    for (int i = 0; i < m_clipList->count(); ++i)
        setClipWarning(m_clipList->item(i), {});
    updateWarning(m_clipList->currentItem());
    QMessageBox::information(this, "Clear Saved Data", "Saved clip error history cleared.");
}

// Show the red banner if the selected clip is corrupted, hide it if not
void ClipBrowser::updateWarning(QListWidgetItem* item)
{
    const QString reason = item ? item->data(CorruptedRole).toString() : QString();
    m_warning->setText("⚠  " + reason);   // ⚠ is the ⚠ symbol
    m_warning->setVisible(!reason.isEmpty());
    updateClipActions();
}

// The player and slider both use milliseconds, so seeking needs no conversion.
QHBoxLayout* ClipBrowser::createTimeline()
{
    auto* row = new QHBoxLayout;
    auto* elapsed = new QLabel("0:00");
    auto* seek = new QSlider(Qt::Horizontal);
    auto* total = new QLabel("0:00");
    row->addWidget(elapsed);
    row->addWidget(seek, 1);
    row->addWidget(total);

    auto* seekStyle = new SeekStyle;
    seekStyle->setParent(seek);
    seek->setStyle(seekStyle);
    seek->setAccessibleName("Playback position");
    seek->setFocusPolicy(Qt::TabFocus);   // mouse clicks keep arrow keys on the clip list
    seek->setSingleStep(1000);
    seek->setPageStep(10000);
    seek->setTracking(false);   // preview while dragging, seek on release

    // Duration and seekability can arrive in either order when opening a clip.
    auto updateRange = [this, seek, elapsed, total] {
        const auto status = m_player->mediaStatus();
        const bool ready = status != QMediaPlayer::NoMedia && status != QMediaPlayer::LoadingMedia
                        && status != QMediaPlayer::InvalidMedia;
        const qint64 duration = ready ? m_player->duration() : 0;
        seek->setEnabled(duration > 0 && m_player->isSeekable());
        seek->setRange(0, int(duration));
        total->setText(formatTime(duration));
        elapsed->setMinimumWidth(total->sizeHint().width());   // keep the track still as digits change
        if (!seek->isSliderDown())
            seek->setValue(int(m_player->position()));
    };
    connect(m_player, &QMediaPlayer::durationChanged, this, updateRange);
    connect(m_player, &QMediaPlayer::seekableChanged, this, updateRange);
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this, updateRange);
    updateRange();

    auto showTime = [elapsed](int ms) { elapsed->setText(formatTime(ms)); };
    connect(seek, &QSlider::valueChanged, elapsed, showTime);
    connect(seek, &QSlider::sliderMoved, elapsed, showTime);

    // Don't let the playback clock pull the handle away from the mouse.
    connect(m_player, &QMediaPlayer::positionChanged, seek, [seek](qint64 ms) {
        if (!seek->isSliderDown())
            seek->setValue(int(ms));
    });

    // Only user actions seek. Calling setValue() above doesn't trigger this signal.
    connect(seek, &QSlider::actionTriggered, this, [this, seek] {
        m_player->setPosition(seek->sliderPosition());
    });
    return row;
}

void ClipBrowser::togglePlayPause()
{
    if (m_player->playbackState() == QMediaPlayer::PlayingState)
        m_player->pause();
    else
        m_player->play();
}

void ClipBrowser::rateSelected(int stars)
{
    auto* item = m_clipList->currentItem();
    if (!item || !item->isSelected() || item->isHidden())
        return;
    const auto key = item->data(RatingKeyRole).toString();
    QSettings settings("Framewatch", "Framewatch");
    if (stars)
        settings.setValue(key, stars);
    else
        settings.remove(key);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        updateClipActions();
        QMessageBox::warning(this, "My rating", "Couldn't save your rating.");
        return;
    }
    displayRating(item, stars);
    showOnly(m_filterHeight);
}

void ClipBrowser::updateClipActions()
{
    const auto* item = m_clipList->currentItem();
    const bool selected = item && item->isSelected() && !item->isHidden();
    const int stars = selected ? item->data(RatingRole).toInt() : 0;
    for (int i = 0; i < 5; ++i) {
        m_stars[i]->setEnabled(selected);
        m_stars[i]->setChecked(i < stars);
        m_stars[i]->setText(i < stars ? QStringLiteral("\u2605") : QStringLiteral("\u2606"));
    }
    m_clearRating->setEnabled(stars > 0);
    m_delete->setEnabled(selected);
    m_check->setEnabled(selected);
    m_repair->setVisible(canRepair(item));
    m_frame->setEnabled(selected);
    const bool ready = selected && m_player->isSeekable() && m_player->duration() > 0;
    m_trim->setEnabled(ready);
    if (ready)
        m_trim->setDuration(m_player->duration());
    auto mark = [](QString label, qint64 ms) {
        if (ms >= 0)
            label += " " + formatTime(ms) + QString(".%1").arg(ms % 1000, 3, 10, QChar('0'));
        return label;
    };
    const auto start = m_trim->startMs(), end = m_trim->endMs();
    m_range->setText(ready ? mark("Start", start) + "    " + mark("End", end)
                             + "    " + mark("Length", end - start) : "Drag the handles to trim");
    m_export->setEnabled(ready && end > start);
    const bool whole = ready && start == 0 && end == m_player->duration();
    m_export->setText(whole ? "Save Video" : "Save Clip");
    m_export->setToolTip(whole ? "Export the entire video to the Videos destination"
                              : "Export the highlighted section to the Clips destination");
}

void ClipBrowser::saveFrame()
{
    const auto frame = m_player->videoSink()->videoFrame();
    const auto image = frame.toImage();
    if (image.isNull()) {
        QMessageBox::warning(this, "Save Frame", "Play or seek to a visible frame first.");
        return;
    }
    const QString folder = outputFolder("Screenshots");
    if (folder.isEmpty() || !QDir().mkpath(folder)) {
        QMessageBox::warning(this, "Save Frame", "Couldn't create the Screenshots folder.");
        return;
    }
    const auto base = QFileInfo(m_player->source().toLocalFile()).completeBaseName();
    QTemporaryFile file(QDir(folder).filePath(base + "_" + QString::number(m_player->position()) + "ms_XXXXXX.png"));
    if (!file.open() || !image.save(&file, "PNG") || !file.flush()) {
        QMessageBox::warning(this, "Save Frame", "Couldn't write the PNG. Check permissions and free space.");
        return;
    }
    file.setAutoRemove(false);
    file.close();
    QMessageBox result(QMessageBox::Information, "Saved Frame", QDir::toNativeSeparators(file.fileName()),
                       QMessageBox::Close, this);
    auto* view = result.addButton("View Screenshot", QMessageBox::AcceptRole);
    result.exec();
    if (result.clickedButton() == view) {
        m_tabs->setCurrentIndex(Screenshots);
        m_screenshots->setFiles(screenshots(), file.fileName());
    }
}

void ClipBrowser::exportSettings()
{
    QDialog dialog(this);
    dialog.setWindowTitle("Framewatch Settings");
    dialog.setMinimumWidth(620);
    auto* layout = new QVBoxLayout(&dialog);
    auto* folders = new QGroupBox("Save locations");
    auto* grid = new QGridLayout(folders);
    grid->setColumnStretch(1, 1);
    layout->addWidget(folders);
    QMap<QString, QLineEdit*> paths;
    for (const auto& name : QStringList{"Videos", "Clips", "Screenshots"}) {
        const int row = paths.size();
        auto* path = new QLineEdit(QDir::toNativeSeparators(configuredFolder(name)));
        paths.insert(name, path);
        path->setReadOnly(true);
        path->setAccessibleName(name + " folder");
        path->setPlaceholderText(name == "Videos" ? "Default (see below)"
                                                  : QDir::toNativeSeparators(defaultFolder(name)));
        auto* browse = new QPushButton("Browse...");
        auto* reset = new QPushButton("Reset");
        grid->addWidget(new QLabel(name), row, 0);
        grid->addWidget(path, row, 1);
        grid->addWidget(browse, row, 2);
        grid->addWidget(reset, row, 3);
        connect(reset, &QPushButton::clicked, path, &QLineEdit::clear);
        connect(browse, &QPushButton::clicked, &dialog, [path, name, &dialog] {
            const QString initial = path->text().isEmpty()
                ? QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) : path->text();
            const auto folder = QFileDialog::getExistingDirectory(&dialog, "Choose " + name + " folder", initial);
            if (!folder.isEmpty())
                path->setText(QDir::toNativeSeparators(folder));
        });
    }
    auto* hint = new QLabel("Videos applies to full exports and repaired copies. By default, full exports go to "
                            "Videos/Framewatch/Clips and repairs stay beside the original. Clips applies to trimmed sections.");
    hint->setWordWrap(true);
    grid->addWidget(hint, 3, 0, 1, 4);
    auto* group = new QGroupBox("Clip Export");
    layout->addWidget(group);
    auto* options = new QVBoxLayout(group);
    auto* encoder = new QComboBox;
    encoder->addItem("Auto (NVIDIA first, CPU fallback)", int(Encoder::Auto));
    encoder->addItem("NVIDIA NVENC H.264 (GPU)", int(Encoder::Nvidia));
    encoder->addItem("NVIDIA NVENC H.265 / HEVC (GPU)", int(Encoder::NvidiaHevc));
    encoder->addItem("Software x264 (CPU)", int(Encoder::Cpu));
    encoder->setCurrentIndex(encoder->findData(int(savedEncoder())));
    auto* label = new QLabel("&Video encoder");
    label->setBuddy(encoder);
    options->addWidget(label);
    options->addWidget(encoder);
    auto* quality = new QComboBox;
    quality->addItem(ClipRepair::qualityName(Quality::Fastest) + " (lower detail)", int(Quality::Fastest));
    quality->addItem(ClipRepair::qualityName(Quality::Balanced) + " (default)", int(Quality::Balanced));
    quality->addItem(ClipRepair::qualityName(Quality::Best) + " (slower)", int(Quality::Best));
    quality->setCurrentIndex(quality->findData(int(savedQuality())));
    auto* qualityLabel = new QLabel("Speed and &quality");
    qualityLabel->setBuddy(quality);
    options->addWidget(qualityLabel);
    options->addWidget(quality);
    const auto rates = savedRates(true);
    auto* manual = new QCheckBox("Set video bitrate (VBR) instead of automatic quality");
    manual->setChecked(savedRates().videoKbps > 0);
    options->addWidget(manual);
    auto* gridRates = new QGridLayout;
    options->addLayout(gridRates);
    auto videoField = [gridRates](int column, const QString& label, int kbps) {
        auto* field = new QDoubleSpinBox;
        field->setRange(0.1, 500.0);
        field->setDecimals(1);
        field->setSingleStep(0.5);
        field->setSuffix(" Mbps");
        field->setValue(kbps / 1000.0);
        field->setAccessibleName(label);
        gridRates->addWidget(new QLabel(label), 0, column);
        gridRates->addWidget(field, 1, column);
        return field;
    };
    auto* target = videoField(0, "Target video", rates.videoKbps);
    auto* peak = videoField(1, "Maximum video", rates.peakKbps);
    auto* audio = new QSpinBox;
    audio->setRange(32, 320);
    audio->setSingleStep(32);
    audio->setSuffix(" kbps");
    audio->setValue(rates.audioKbps);
    audio->setAccessibleName("AAC per track");
    gridRates->addWidget(new QLabel("AAC per track"), 0, 2);
    gridRates->addWidget(audio, 1, 2);
    auto* estimate = new QLabel;
    estimate->setWordWrap(true);
    options->addWidget(estimate);
    const auto duration = m_trim->isEnabled() ? m_trim->endMs() - m_trim->startMs() : 0;
    const int tracks = m_player->audioTracks().size();
    auto refresh = [=] {
        const bool enabled = manual->isChecked();
        target->setEnabled(enabled);
        peak->setEnabled(enabled);
        peak->setMinimum(target->value());
        if (!enabled) {
            estimate->setText("Automatic video bitrate varies with the quality preset and scene detail.");
            return;
        }
        const double kbps = target->value() * 1000 + tracks * audio->value();
        const auto bytes = qRound64(kbps * (duration > 0 ? duration : 60000) / 8.0);
        estimate->setText(QString("Estimated %1 %2 at target bitrate. Actual size varies.")
                          .arg(formatSize(bytes), duration > 0 ? "for the selection" : "per minute"));
    };
    connect(manual, &QCheckBox::toggled, &dialog, refresh);
    connect(target, &QDoubleSpinBox::valueChanged, &dialog, refresh);
    connect(audio, &QSpinBox::valueChanged, &dialog, refresh);
    refresh();
    auto* verify = new QCheckBox("Verify the entire clip after export (slower)");
    verify->setChecked(verifyExports());
    options->addWidget(verify);
    options->addWidget(new QLabel("Applies to future exports. Repairs are always verified."));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    auto* clear = buttons->addButton("Clear Saved Data...", QDialogButtonBox::ActionRole);
    auto* history = buttons->addButton("Export History...", QDialogButtonBox::ActionRole);
    connect(history, &QPushButton::clicked, &dialog, [&dialog] { showHistory(&dialog); });
    connect(clear, &QPushButton::clicked, this, &ClipBrowser::clearSavedData);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QSettings settings("Framewatch", "Framewatch");
    for (auto it = paths.cbegin(); it != paths.cend(); ++it)
        settings.setValue("Folders/" + it.key(), QDir::fromNativeSeparators(it.value()->text()));
    settings.setValue("Export/Encoder", encoder->currentData());
    settings.setValue("Export/Quality", quality->currentData());
    settings.setValue("Export/UseBitrate", manual->isChecked());
    settings.setValue("Export/VideoKbps", qRound(target->value() * 1000));
    settings.setValue("Export/PeakKbps", qRound(peak->value() * 1000));
    settings.setValue("Export/AudioKbps", audio->value());
    settings.setValue("Export/Verify", verify->isChecked());
    settings.sync();
    if (settings.status() != QSettings::NoError)
        QMessageBox::warning(this, "Framewatch Settings", "Couldn't save settings.");
    scanExports();
    if (m_tabs->currentIndex() == Screenshots)
        m_screenshots->setFiles(screenshots());
}

void ClipBrowser::runAction(Action action)
{
    const auto* item = m_clipList->currentItem();
    if (!item || !item->isSelected() || item->isHidden())
        return;
    if (action == Action::Repair && !canRepair(item))
        return;

    if (m_player->isPlaying())
        m_player->pause();
    const QString title = action == Action::Check ? "Check Recovery" :
                          action == Action::Export ? m_export->text() : "Repair Clip";
    const QFileInfo file(item->data(PathRole).toString());
    ClipRepair job(file, m_player->duration());
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    dialog.setMinimumWidth(420);
    auto* layout = new QVBoxLayout(&dialog);
    auto* label = new QLabel("Preparing a separate copy...");
    auto* bar = new QProgressBar;
    bar->setRange(0, 0);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    layout->addWidget(label);
    layout->addWidget(bar);
    layout->addWidget(buttons);

    connect(&job, &ClipRepair::progress, &dialog, [label, bar](const QString& stage, int percent) {
        label->setText(stage);
        bar->setRange(0, percent < 0 ? 0 : 100);
        bar->setValue(qMax(0, percent));
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(&job, &ClipRepair::finished, &dialog, &QDialog::accept);
    const bool verify = action != Action::Export || verifyExports();
    const auto quality = savedQuality();
    const auto rates = savedRates();
    const auto encoder = savedEncoder();
    const auto start = m_trim->startMs(), end = m_trim->endMs();
    QTimer::singleShot(0, &job, [=, this, &job] {
        if (action == Action::Check)
            job.checkRecovery();
        else if (action == Action::Export) {
            const bool whole = start == 0 && end == m_player->duration();
            job.exportRange(start, end, outputFolder(whole ? "Videos" : "Clips"), encoder, verify, quality, rates);
        } else
            job.start(configuredFolder("Videos"));
    });
    if (dialog.exec() != QDialog::Accepted)
        return;   // closing the dialog destroys the job and its temporary files

    if (!job.errorString().isEmpty()) {
        QMessageBox::warning(this, title, job.errorString() + "\n\nThe original clip is unchanged.");
        return;
    }
    if (action == Action::Check) {
        QMessageBox::information(this, title, "FFmpeg decoded a video frame. Partial recovery may be possible. "
                                 "Use Repair Clip to create and verify a copy.");
        return;
    }

    const bool saved = action == Action::Export;
    if (saved)
        playExportSound(this);
    auto* copy = addClip(QFileInfo(job.outputPath()), saved);
    m_clipList->sortItems();
    showOnly(m_filterHeight);

    QMessageBox result(saved ? QMessageBox::NoIcon : QMessageBox::Information, title,
                       saved ? "Export completed in " + job.exportTime() : QString("Saved a verified copy."),
                       QMessageBox::Close, this);
    result.setTextFormat(Qt::PlainText);
    const QString method = job.reencoded() ? "Re-encoded the readable frames." : "Copied the streams without re-encoding.";
    QString details = QDir::toNativeSeparators(job.outputPath());
    if (action == Action::Export) {
        const auto bytes = QFileInfo(job.outputPath()).size();
        const auto duration = job.outputTimeMs() > 0 ? job.outputTimeMs() : end - start;
        auto mbps = [](double kbps) { return QString::number(kbps / 1000, 'f', 2) + " Mbps"; };
        const auto average = mbps(8.0 * bytes / duration);
        const auto time = job.exportTime();
        const auto preset = ClipRepair::qualityName(quality);
        const QVariantMap entry{
            {"Date", QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss")},
            {"Source", file.absoluteFilePath()}, {"Saved file", job.outputPath()},
            {"Range (seconds)", QString("%1 - %2").arg(start / 1000.0, 0, 'f', 3).arg(end / 1000.0, 0, 'f', 3)},
            {"Export time", time}, {"File size", formatSize(bytes)}, {"Average data rate", average},
            {"Encoder choice", encoder == Encoder::Auto ? QString("Auto") : job.encoderName()},
            {"Actual encoder", job.encoderName()}, {"Quality", preset}, {"FFmpeg preset", job.presetName()},
            {"Rate control", job.rateControl()}, {"Target video", rates.videoKbps ? mbps(rates.videoKbps) : "Auto"},
            {"Maximum video", rates.videoKbps ? mbps(rates.peakKbps) : "Auto"},
            {"AAC per track", QString::number(rates.audioKbps) + " kbps"}, {"Verification", verify ? "On" : "Off"}
        };
        QSettings settings("Framewatch", "Framewatch");
        auto history = settings.value(historyKey).toList();
        history.prepend(entry);
        settings.setValue(historyKey, history.mid(0, 100));
        settings.sync();
        details += "\n\n" + job.encoderName() + " / " + preset + " / " + job.rateControl()
                 + "\n" + formatSize(bytes) + "   |   " + average + " average"
                 + (verify ? "   |   Verified" : "");
        if (settings.status() != QSettings::NoError)
            details += "\nCouldn't save the export history.";
    }
    if (action == Action::Repair)
        details += "\n\n" + method + " Damaged sections may be missing. The original clip is unchanged.";
    result.setInformativeText(details);
    auto* play = result.addButton("Play Copy", QMessageBox::AcceptRole);
    play->setEnabled(saved != m_saved || !copy->isHidden());
    result.exec();
    if (result.clickedButton() == play) {
        m_tabs->setCurrentIndex(saved ? SavedClips : Videos);
        m_clipList->setCurrentItem(copy);
    }
}

// Move the selected clip to the Recycle Bin, so a mistake can still be undone
void ClipBrowser::deleteClip()
{
    QListWidgetItem* item = m_clipList->currentItem();
    if (!item || !item->isSelected() || item->isHidden()) return;

    const QFileInfo file(item->data(PathRole).toString());

    // Always ask before touching the user's files. question() waits here
    // until a button is clicked, then returns which one.
    const auto answer = QMessageBox::question(
        this, "Delete clip", "Move this clip to the Recycle Bin?\n\n" + QDir::toNativeSeparators(file.absoluteFilePath()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    // The player has the file open, and Windows won't move a file that's
    // still open. Giving the player an empty source makes it close the file.
    m_player->setSource(QUrl());

    if (!QFile::moveToTrash(file.absoluteFilePath())) {
        QMessageBox::warning(this, "Delete clip", "Couldn't move " + file.fileName() + " to the Recycle Bin.\n"
                             "It may be open in another program.");
        playClip(item);   // load it again so the player isn't left empty
        return;
    }

    // Deselect it before removing it. If the selected clip disappears, the list
    // selects the one above it instead, and playClip() would start playing that.
    m_clipList->setCurrentItem(nullptr);
    delete item;   // deleting a QListWidgetItem also removes it from the list

    m_info->setText("Select a clip");
    updateWarning(nullptr);
    updateTotals();
}
