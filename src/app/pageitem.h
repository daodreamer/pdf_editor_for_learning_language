#pragma once
#include <QColor>
#include <QImage>
#include <QQuickItem>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class PageItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QImage image READ image WRITE present NOTIFY imageChanged)
public:
    explicit PageItem(QQuickItem* parent = nullptr);
    void present(QImage image);
    QImage image() const { return image_; }
signals:
    void imageChanged();
protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
private:
    QImage image_;
    quint64 revision_ = 0;
};

class SelectionItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariantList rectangles READ rectangles WRITE setRectangles NOTIFY rectanglesChanged)
    // Fill of every rectangle; the default is the text selection's ~41% system blue.
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged)
public:
    explicit SelectionItem(QQuickItem* parent=nullptr) : QQuickItem(parent) { setFlag(ItemHasContents); }
    QVariantList rectangles() const { return rectangles_; }
    void setRectangles(QVariantList rectangles) {
        if (rectangles_==rectangles) return;
        rectangles_=std::move(rectangles); update(); emit rectanglesChanged();
    }
    QColor color() const { return color_; }
    void setColor(QColor color) { if (color_==color) return; color_=color; update(); emit colorChanged(); }
signals:
    void rectanglesChanged();
    void colorChanged();
protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
private:
    QVariantList rectangles_;
    QColor color_{40,125,240,105};
};
