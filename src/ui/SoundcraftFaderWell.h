#ifndef SOUNDCRAFTFADERWELL_H
#define SOUNDCRAFTFADERWELL_H

#include <QColor>
#include <QFont>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>
#include <QString>
#include <QSvgRenderer>
#include <QWheelEvent>
#include <QWidget>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

class SoundcraftFaderWell : public QWidget {
public:
    explicit SoundcraftFaderWell(bool stereoMeter, bool masterRedCap, QWidget *parent = nullptr)
        : QWidget(parent),
          m_channelCount(stereoMeter ? 2 : 1),
          m_masterRedCap(masterRedCap) {
        m_liveMask.fill(true);
        m_lastSegs.fill(-1);
        m_lastPks.fill(-1);
        setMinimumHeight(168);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setCursor(Qt::PointingHandCursor);
    }

    static QString formatGainDb(int gainPercent) {
        if (gainPercent <= 0)
            return QStringLiteral("-INF dB");
        if (gainPercent >= 100)
            return QStringLiteral("0.0 dB");
        const double db = 20.0 * std::log10(static_cast<double>(gainPercent) / 100.0);
        return QString("%1 dB").arg(db, 0, 'f', 1);
    }

    void setChannelCount(int count) {
        const int clamped = std::clamp(count, 1, 16);
        if (m_channelCount != clamped) {
            m_channelCount = clamped;
            update();
        }
    }

    int channelCount() const { return m_channelCount; }

    void setValue(int gainPercent) {
        const int clamped = std::clamp(gainPercent, 0, 100);
        if (m_value != clamped) {
            m_value = clamped;
            update();
        }
    }

    int value() const { return m_value; }

    void setOnValueChanged(std::function<void(int)> cb) {
        m_onValueChanged = std::move(cb);
    }

    // 1..16 channel meters with per-channel active mask
    void setMultiLevels(const float *levels, const bool *liveMask, int count) {
        const int effCount = std::clamp(count, 1, 16);
        bool changed = (m_channelCount != effCount);
        m_channelCount = effCount;

        auto toNorm = [](float lin) -> float {
            if (lin <= 0.0001f)
                return 0.0f;
            const float db = 20.0f * std::log10(std::clamp(lin, 0.0f, 1.0f));
            return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
        };

        for (int c = 0; c < effCount; ++c) {
            const float n = levels ? toNorm(levels[c]) : 0.0f;
            const bool live = liveMask ? liveMask[c] : true;

            m_levels[c] = (n >= m_levels[c]) ? n : std::max(0.0f, m_levels[c] * 0.80f - 0.01f);
            if (n >= m_peakHolds[c]) {
                m_peakHolds[c] = n;
                m_peakTicks[c] = 8;
            } else if (m_peakTicks[c] > 0) {
                --m_peakTicks[c];
            } else {
                m_peakHolds[c] = std::max(m_levels[c], m_peakHolds[c] - 0.035f);
            }

            const int seg = static_cast<int>(std::round(m_levels[c] * kSegments));
            const int pk = static_cast<int>(std::round(m_peakHolds[c] * kSegments));
            if (seg != m_lastSegs[c] || pk != m_lastPks[c] || live != m_liveMask[c]) {
                m_lastSegs[c] = seg;
                m_lastPks[c] = pk;
                m_liveMask[c] = live;
                changed = true;
            }
        }

        if (changed)
            update();
    }

    void setLevels(float linearL, float linearR, bool liveColor) {
        const int cnt = std::clamp(m_channelCount, 1, 2);
        const float lv[2] = {linearL, (cnt > 1) ? linearR : linearL};
        const bool lm[2] = {liveColor, liveColor};
        setMultiLevels(lv, lm, cnt);
    }

protected:
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            m_dragging = true;
            updateValueFromY(static_cast<int>(event->position().y()));
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override {
        if (m_dragging && (event->buttons() & Qt::LeftButton)) {
            updateValueFromY(static_cast<int>(event->position().y()));
            event->accept();
            return;
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            m_dragging = false;
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            setUserValue(100); // 0.0 dB unity
            event->accept();
            return;
        }
        QWidget::mouseDoubleClickEvent(event);
    }

    void wheelEvent(QWheelEvent *event) override {
        const int delta = event->angleDelta().y();
        if (delta != 0) {
            const int step = (delta > 0) ? 2 : -2;
            setUserValue(std::clamp(m_value + step, 0, 100));
            event->accept();
            return;
        }
        QWidget::wheelEvent(event);
    }

    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const int w = width();
        const int h = height();
        const int nCh = std::clamp(m_channelCount, 1, 16);
        const bool showBottomLabels = (nCh >= 2);
        const int topPad = kCapH / 2 + 2;
        const int botPad = kCapH / 2 + (showBottomLabels ? 10 : 4);
        const int travel = std::max(40, h - topPad - botPad);

        // Layout: meter(s), dB scale, fader
        int barW = 8;
        int barGap = 0;
        if (nCh == 2) {
            barW = 7;
            barGap = 3;
        } else if (nCh <= 6) {
            barW = 5;
            barGap = 2;
        } else if (nCh <= 8) {
            barW = 4;
            barGap = 2;
        } else {
            barW = 3;
            barGap = 1;
        }
        const int meterTotalW = nCh * barW + (nCh - 1) * barGap;
        constexpr int scaleColW = 17;
        const int gapMeterToScale = (nCh > 8) ? 4 : 5;
        const int gapScaleToCap = (nCh > 8) ? 4 : 5;
        const int clusterW = meterTotalW + gapMeterToScale + scaleColW + gapScaleToCap + kCapW;

        const int meterZoneX = std::max(3, (w - clusterW) / 2);
        const int scaleLeftX = meterZoneX + meterTotalW + gapMeterToScale;
        const int capLeftX = scaleLeftX + scaleColW + gapScaleToCap;
        const int faderCenterX = capLeftX + kCapW / 2;

        // Meter bezel
        const QRectF meterBezel(meterZoneX - 2, topPad - 2, meterTotalW + 4, travel + 4);
        p.setPen(QPen(QColor(36, 40, 48), 1.0));
        p.setBrush(QColor(8, 10, 14));
        p.drawRoundedRect(meterBezel, 2.0, 2.0);

        auto drawSegmentedBar = [&](int bx, int litSegs, int peakSeg, bool liveColor) {
            const qreal segStep = static_cast<qreal>(travel) / static_cast<qreal>(kSegments);
            const qreal segH = std::max(1.6, segStep - 1.3);
            for (int s = 0; s < kSegments; ++s) {
                const qreal sy = (topPad + travel) - (s + 1) * segStep + 0.6;
                const bool isLit = (s < litSegs) || (peakSeg > 0 && s == peakSeg - 1);
                QColor c(22, 25, 32);
                if (isLit) {
                    if (!liveColor) {
                        c = (s >= kSegments - 2) ? QColor(161, 161, 170) : QColor(115, 118, 128);
                    } else if (s >= kSegments - 2) {
                        c = QColor(239, 68, 68);   // Clip
                    } else if (s >= kSegments - 8) {
                        c = QColor(234, 179, 8);   // Warn
                    } else {
                        c = QColor(34, 197, 94);   // Nominal
                    }
                }
                p.fillRect(QRectF(bx, sy, barW, segH), c);
            }
        };

        for (int c = 0; c < nCh; ++c) {
            const int bx = meterZoneX + c * (barW + barGap);
            drawSegmentedBar(bx, std::max(0, m_lastSegs[c]), std::max(0, m_lastPks[c]), m_liveMask[c]);
        }

        if (showBottomLabels) {
            QFont lf = font();
            lf.setPixelSize(nCh > 8 ? 7 : (nCh > 2 ? 7 : 8));
            lf.setBold(true);
            p.setFont(lf);
            p.setPen(QColor(148, 163, 184));
            if (nCh == 2) {
                p.drawText(QRectF(meterZoneX - 2, topPad + travel + 2, barW + 4, 10), Qt::AlignCenter, QStringLiteral("L"));
                p.drawText(QRectF(meterZoneX + barW + barGap - 2, topPad + travel + 2, barW + 4, 10), Qt::AlignCenter, QStringLiteral("R"));
            } else if (nCh <= 8) {
                for (int c = 0; c < nCh; ++c) {
                    const int bx = meterZoneX + c * (barW + barGap);
                    p.drawText(QRectF(bx - 2, topPad + travel + 2, barW + 4, 10),
                               Qt::AlignCenter, QString::number(c + 1));
                }
            } else {
                // Label odd channels across stereo pairs for 16-ch
                for (int c = 0; c < nCh; c += 2) {
                    const int pairX = meterZoneX + c * (barW + barGap);
                    const int pairW = barW * 2 + barGap;
                    p.drawText(QRectF(pairX - 2, topPad + travel + 2, pairW + 4, 10),
                               Qt::AlignCenter, QString::number(c + 1));
                }
            }
        }

        // dB scale
        struct DbMark {
            double posRatio; // 1.0 = top (0 dB), 0.0 = bottom (-INF)
            const char *label;
        };
        static const DbMark kMarks[] = {
            {1.00, "0"},
            {0.84, "-6"},
            {0.70, "-12"},
            {0.50, "-24"},
            {0.34, "-40"},
            {0.22, "-50"},
            {0.11, "-60"},
            {0.00, "-80"}
        };

        QFont df = font();
        df.setPixelSize(8);
        p.setFont(df);

        for (int t = 0; t <= 20; ++t) {
            const qreal ty = topPad + travel * (1.0 - t / 20.0);
            const bool major = (t % 2 == 0);
            p.setPen(QPen(major ? QColor(88, 96, 112) : QColor(48, 52, 62), 1.0));
            p.drawLine(QPointF(capLeftX - (major ? 3 : 1), ty),
                       QPointF(faderCenterX - 4, ty));
            p.drawLine(QPointF(faderCenterX + 4, ty),
                       QPointF(std::min<qreal>(w - 2, capLeftX + kCapW + (major ? 3 : 1)), ty));
        }

        p.setPen(QColor(156, 163, 175));
        for (const auto &mk : kMarks) {
            const qreal my = topPad + travel * (1.0 - mk.posRatio);
            p.drawText(QRectF(scaleLeftX, my - 5.0, scaleColW, 10.0),
                       Qt::AlignRight | Qt::AlignVCenter,
                       QString::fromLatin1(mk.label));
        }

        // Fader track
        const QRectF slotRect(faderCenterX - 3.0, topPad - 4.0, 6.0, travel + 8.0);
        p.setPen(QPen(QColor(42, 46, 56), 1.0));
        p.setBrush(QColor(6, 7, 10));
        p.drawRoundedRect(slotRect, 2.5, 2.5);

        // Fader cap
        const qreal ratio = static_cast<qreal>(m_value) / 100.0;
        const qreal centerY = topPad + (1.0 - ratio) * travel;
        const QRectF capTarget(faderCenterX - kCapW / 2.0, centerY - kCapH / 2.0, kCapW, kCapH);
        const QPixmap capPm = cachedCapPixmap(m_masterRedCap, devicePixelRatioF(), kCapW, kCapH);
        p.drawPixmap(capTarget.toRect(), capPm);
    }

private:
    static constexpr int kSegments = 30;
    static constexpr int kCapW = 30;
    static constexpr int kCapH = 48;

    static QPixmap cachedCapPixmap(bool redCap, qreal dpr, int w, int h) {
        const qreal effDpr = std::max(1.0, dpr);
        const int dprKey = qRound(effDpr * 100.0);
        const QString cacheKey = QStringLiteral("now2mix_fader_cap_%1_%2_%3x%4")
                                     .arg(redCap ? 1 : 0)
                                     .arg(dprKey)
                                     .arg(w)
                                     .arg(h);
        QPixmap pm;
        if (!QPixmapCache::find(cacheKey, &pm)) {
            QSvgRenderer renderer(redCap ? QStringLiteral(":/icons/fader_cap_red.svg")
                                         : QStringLiteral(":/icons/fader_cap_silver.svg"));
            pm = QPixmap(qRound(w * effDpr), qRound(h * effDpr));
            pm.fill(Qt::transparent);
            QPainter ptr(&pm);
            ptr.setRenderHint(QPainter::Antialiasing, true);
            renderer.render(&ptr, QRectF(0, 0, pm.width(), pm.height()));
            ptr.end();
            pm.setDevicePixelRatio(effDpr);
            QPixmapCache::insert(cacheKey, pm);
        }
        return pm;
    }

    void updateValueFromY(int mouseY) {
        const int topPad = kCapH / 2 + 2;
        const int botPad = kCapH / 2 + ((m_channelCount >= 2) ? 10 : 4);
        const int travel = std::max(40, height() - topPad - botPad);
        const double norm = 1.0 - static_cast<double>(mouseY - topPad) / static_cast<double>(travel);
        setUserValue(std::clamp(static_cast<int>(std::lround(norm * 100.0)), 0, 100));
    }

    void setUserValue(int nextVal) {
        if (m_value != nextVal) {
            m_value = nextVal;
            update();
            if (m_onValueChanged)
                m_onValueChanged(m_value);
        }
    }

    int m_channelCount = 2;
    bool m_masterRedCap = false;
    bool m_dragging = false;
    int m_value = 100;

    std::array<float, 16> m_levels{};
    std::array<float, 16> m_peakHolds{};
    std::array<int, 16> m_peakTicks{};
    std::array<bool, 16> m_liveMask{};
    std::array<int, 16> m_lastSegs{};
    std::array<int, 16> m_lastPks{};

    std::function<void(int)> m_onValueChanged;
};

#endif // SOUNDCRAFTFADERWELL_H
