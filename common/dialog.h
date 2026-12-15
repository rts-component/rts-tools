#ifndef COMMON_DIALOG_H
#define COMMON_DIALOG_H

#include <QDialog>
#include <QPointer>
#include <QShowEvent>
#include <QWidget>

// 独立顶层对话框：把 owner 只作为居中参考，不作为 Qt 父窗口。
// 某些平台/窗口管理器会把带父控件的对话框和主界面绑定，拖动或缩放对话框时
// 主界面也会跟着移动/缩小，所以这里显式创建独立的 Qt::Dialog 顶层窗口。
class IndependentDialog : public QDialog
{
public:
    explicit IndependentDialog(QWidget *owner = nullptr)
        : QDialog(nullptr)
        , m_owner(owner ? owner->window() : nullptr)
    {
        setWindowFlags(Qt::Dialog | Qt::WindowTitleHint | Qt::WindowSystemMenuHint
                       | Qt::WindowCloseButtonHint);
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        if (!m_centered) {
            m_centered = true;
            if (m_owner) {
                QRect rect = this->rect();
                rect.moveCenter(m_owner->frameGeometry().center());
                move(rect.topLeft());
            }
        }
        QDialog::showEvent(event);
    }

private:
    QPointer<QWidget> m_owner;
    bool m_centered = false;
};

#endif // COMMON_DIALOG_H
