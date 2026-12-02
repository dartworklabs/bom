#ifndef QVLOADINGINDICATOR_H
#define QVLOADINGINDICATOR_H

#include <QWidget>
#include <QTimer>
#include <QVariantAnimation>

// A small "Loading…" badge near the bottom of the view while a file takes a while to load, e.g.
// while a cloud drive downloads it. It appears only after a short delay so that quick loads don't
// flash it, and it fades in and out.
class QVLoadingIndicator : public QWidget
{
    Q_OBJECT

public:
    explicit QVLoadingIndicator(QWidget *parent);

    void setLoading(bool loading);

    // Keeps the badge centered near the bottom of the parent
    void updatePosition();

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void fadeTo(qreal targetOpacity);

    QString text;
    QTimer showDelayTimer;
    QVariantAnimation fadeAnimation;
    QVariantAnimation spinAnimation;
    qreal opacity = 0;
    int spinAngle = 0;
    bool isLoading = false;

    constexpr static int SHOW_DELAY_MS = 250;
    constexpr static int FADE_MS = 150;
    constexpr static int SPIN_MS = 900;
    constexpr static int BOTTOM_MARGIN = 24;
    constexpr static int PADDING = 12;
    constexpr static int SPINNER_SIZE = 14;
    constexpr static int SPACING = 8;
};

#endif // QVLOADINGINDICATOR_H
