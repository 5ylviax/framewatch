#pragma once

#include <QDesktopServices>
#include <QFileInfo>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QUrl>

class ScreenshotPreview final : public QWidget
{
public:
    QPixmap image;
    QString message;

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().base());
        if (image.isNull()) {
            painter.setPen(palette().text().color());
            painter.drawText(rect(), Qt::AlignCenter, message);
            return;
        }
        QRect target(QPoint(), image.size().scaled(size(), Qt::KeepAspectRatio));
        target.moveCenter(rect().center());
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(target, image);
    }
};

class ScreenshotBrowser final : public QWidget
{
public:
    ScreenshotBrowser()
    {
        auto* layout = new QHBoxLayout(this);
        layout->addWidget(m_list, 1);
        auto* right = new QVBoxLayout;
        layout->addLayout(right, 3);
        right->addWidget(m_preview, 1);
        auto* row = new QHBoxLayout;
        right->addLayout(row);
        auto* details = new QLabel;
        details->setTextFormat(Qt::PlainText);
        details->setWordWrap(true);
        row->addWidget(details, 1);
        auto* folder = new QPushButton("Open Folder");
        row->addWidget(folder);
        folder->setEnabled(false);
        m_preview->message = "Use Save Frame on a video to add a screenshot.";
        connect(m_list, &QListWidget::currentItemChanged, this, [this, details, folder](QListWidgetItem* item) {
            const QFileInfo file(item ? item->data(Qt::UserRole).toString() : QString());
            m_preview->image = item ? QPixmap(file.absoluteFilePath()) : QPixmap();
            m_preview->message = item ? "Couldn't load this screenshot." : "Select a screenshot";
            m_preview->update();
            folder->setEnabled(item != nullptr);
            details->setText(item ? QString("%1   |   %2 x %3   |   %4")
                .arg(file.fileName()).arg(m_preview->image.width()).arg(m_preview->image.height())
                .arg(file.lastModified().toString("yyyy-MM-dd HH:mm")) : QString());
        });
        connect(folder, &QPushButton::clicked, this, [this] {
            if (auto* item = m_list->currentItem())
                QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(item->data(Qt::UserRole).toString()).absolutePath()));
        });
    }

    void setFiles(const QFileInfoList& files, const QString& selected = {})
    {
        const QString previous = selected.isEmpty() && m_list->currentItem()
            ? m_list->currentItem()->data(Qt::UserRole).toString() : selected;
        m_list->clear();
        int row = 0;
        for (const auto& file : files) {
            if (file.absoluteFilePath() == previous)
                row = m_list->count();
            auto* item = new QListWidgetItem(file.fileName(), m_list);
            item->setData(Qt::UserRole, file.absoluteFilePath());
            item->setToolTip(file.absoluteFilePath());
        }
        if (!files.isEmpty())
            m_list->setCurrentRow(row);
        else
            m_preview->message = "Use Save Frame on a video to add a screenshot.";
    }

private:
    QListWidget* m_list = new QListWidget;
    ScreenshotPreview* m_preview = new ScreenshotPreview;
};
