#include "busywindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

#include <variant.h>

BusyWindow* BusyWindow::s_window = nullptr;


BusyWindow::BusyWindow()
	: QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint),
	  m_cancelled(false)
{
	setAttribute(Qt::WA_QuitOnClose, false);         // not counted as an open window (lastWindowClosed)
	setAttribute(Qt::WA_ShowWithoutActivating, true); // doesn't take the focus from the main window
	setWindowTitle(variant::APP_NAME);               // the taskbar entry

	auto frame = new QFrame(this);
	frame->setObjectName("BusyFrame");
	frame->setStyleSheet("#BusyFrame { border: 1px solid palette(mid); }");

	auto icon = new QLabel(frame);
	icon->setPixmap(QApplication::windowIcon().pixmap(32, 32));
	icon->setAlignment(Qt::AlignTop);
	m_label = new QLabel(frame);
	m_label->setWordWrap(true);
	m_label->setMinimumWidth(320);
	m_cancelButton = new QPushButton(tr("Cancel"), frame);
	m_cancelButton->hide();
	connect(m_cancelButton, &QPushButton::clicked, this, [this]() { m_cancelled = true; });

	auto text_layout = new QVBoxLayout;
	text_layout->addWidget(m_label);
	text_layout->addWidget(m_cancelButton, 0, Qt::AlignRight);
	auto frame_layout = new QHBoxLayout(frame);
	frame_layout->setContentsMargins(16, 16, 20, 16);
	frame_layout->setSpacing(14);
	frame_layout->addWidget(icon);
	frame_layout->addLayout(text_layout, 1);
	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(frame);
}

void BusyWindow::setText(const QString& text)
{
	QPoint center = geometry().center();
	m_label->setText(text);
	adjustSize();
	if (isVisible())
		move(center - rect().center());
}

void BusyWindow::showMessage(const QString& text, const QWidget* over)
{
	if (!s_window)
		s_window = new BusyWindow;
	s_window->setText(text);
	if (s_window->isVisible()) {
		s_window->repaint();
		return;
	}

	QPoint center;
	if (over && over->isVisible()) {
		center = over->frameGeometry().center();
	}
	else {
		QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
		if (!screen)
			screen = QGuiApplication::primaryScreen();
		center = screen->availableGeometry().center();
	}
	s_window->move(center - s_window->rect().center());
	s_window->show();
	s_window->raise();
	// The caller blocks the event loop: paint the window now
	QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
	s_window->repaint();
}

void BusyWindow::hideWindow()
{
	delete s_window; // close() would be ignored, see closeEvent()
	s_window = nullptr;
}

bool BusyWindow::isShown()
{
	return s_window && s_window->isVisible();
}

bool BusyWindow::waitFor(const QString& text, const std::function<bool()>& is_ready)
{
	if (!s_window)
		s_window = new BusyWindow;
	s_window->m_cancelled = false;
	s_window->m_cancelButton->show();
	showMessage(text);
	s_window->activateWindow();
	bool is_ok = true;
	while (!is_ready())
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
		if (s_window->m_cancelled) {
			is_ok = false;
			break;
		}
	}
	s_window->m_cancelButton->hide();
	s_window->setText(s_window->m_label->text());
	return is_ok;
}

void BusyWindow::closeEvent(QCloseEvent* event)
{
	// Alt+F4: cancels waiting; the work in progress can't be interrupted
	if (m_cancelButton->isVisible())
		m_cancelled = true;
	event->ignore();
}
