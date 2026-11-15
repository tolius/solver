#ifndef BUSYWINDOW_H
#define BUSYWINDOW_H

#include <QWidget>
#include <functional>

class QLabel;
class QPushButton;


// A small window telling that the program is busy: starting, loading a solution, or closing.
// Loading and freeing a big solution can take a long time while the main window isn't shown yet
// (or is already closed), and the event loop is blocked.
class BusyWindow : public QWidget
{
public:
	// Shows the window with the text: centered over the widget `over` if it's visible,
	// otherwise on the screen with the mouse cursor. If the window is already shown, only the text changes.
	static void showMessage(const QString& text, const QWidget* over = nullptr);
	// Closes the window
	static void hideWindow();
	static bool isShown();
	// Shows the text with a Cancel button and calls `is_ready` (it may block for a short time)
	// until it returns true. Returns false if the user cancelled.
	static bool waitFor(const QString& text, const std::function<bool()>& is_ready);

protected:
	void closeEvent(QCloseEvent* event) override;

private:
	BusyWindow();
	void setText(const QString& text);

	QLabel* m_label;
	QPushButton* m_cancelButton;
	bool m_cancelled;

	static BusyWindow* s_window;
};

#endif // BUSYWINDOW_H
