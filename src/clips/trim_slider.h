#pragma once

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWidget>
#include <functional>

class TrimSlider final : public QWidget
{
public:
    TrimSlider()
    {
        setMinimumWidth(150);
        setFixedHeight(34);
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName("Clip start and end");
        setCursor(Qt::SizeHorCursor);
        setToolTip("Drag either end to trim. Space switches handles. Arrow keys adjust by 100 ms, Shift by 1 second.");
    }

    std::function<void(qint64)> preview;
    qint64 startMs() const { return m_start; }
    qint64 endMs() const { return m_end; }

    void setDuration(qint64 duration)
    {
        if (duration == m_duration)
            return;
        m_end = m_end == m_duration ? duration : qMin(duration, m_end);
        m_start = qMin(m_start, qMax(0LL, m_end - 1));
        m_duration = duration;
        update();
    }

private:
    // Handles sit outside the selection so both remain reachable on very short cuts.
    static constexpr int Grip = 20;
    int span() const { return width() - 2 * Grip; }
    int xAt(qint64 ms) const { return Grip + qRound(double(ms) * span() / qMax(1LL, m_duration)); }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(palette().mid());
        p.drawRoundedRect(Grip, 11, span(), 12, 4, 4);
        if (!isEnabled() || !m_duration)
            return;
        const int left = xAt(m_start), right = xAt(m_end);
        p.fillRect(left, 11, right - left, 12, QColor("#27b5ab"));
        for (bool end : {false, true}) {
            const int x = end ? right : left - Grip;
            p.setPen(Qt::NoPen);
            p.setBrush(hasFocus() && end == m_editEnd ? QColor("#075858") : QColor("#087f79"));
            p.drawRoundedRect(x, 2, Grip, 30, 5, 5);
            p.setPen(QPen(Qt::white, 2));
            for (int dx : {8, 12})
                p.drawLine(x + dx, 11, x + dx, 23);
        }
    }

    void adjust(qint64 ms)
    {
        if (!m_duration)
            return;
        if (m_editEnd)
            m_end = qBound(m_start + 1, ms, m_duration);
        else
            m_start = qBound(0LL, ms, m_end - 1);
        update();
        if (preview)
            preview(m_editEnd ? m_end - 1 : m_start);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        const double x = event->position().x();
        const int left = xAt(m_start), right = xAt(m_end);
        m_editEnd = x >= (left + right) / 2.0;
        const double offset = x - (m_editEnd ? right : left);
        const bool onGrip = m_editEnd ? offset >= 0 && offset <= Grip : offset <= 0 && offset >= -Grip;
        m_anchor = x;
        m_original = m_editEnd ? m_end : m_start;
        if (!onGrip) {
            m_anchor = Grip;
            m_original = 0;
        }
        mouseMoveEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (event->buttons() & Qt::LeftButton)
            adjust(m_original + qRound64((event->position().x() - m_anchor) * m_duration / span()));
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        const qint64 step = event->modifiers() & Qt::ShiftModifier ? 1000 : 100;
        const auto current = m_editEnd ? m_end : m_start;
        switch (event->key()) {
        case Qt::Key_Space: m_editEnd = !m_editEnd; adjust(m_editEnd ? m_end : m_start); break;
        case Qt::Key_Left: adjust(current - step); break;
        case Qt::Key_Right: adjust(current + step); break;
        case Qt::Key_Home: adjust(0); break;
        case Qt::Key_End: adjust(m_duration); break;
        default: QWidget::keyPressEvent(event);
        }
    }

    qint64 m_duration = 0, m_start = 0, m_end = 0, m_original = 0;
    double m_anchor = 0;
    bool m_editEnd = false;
};
