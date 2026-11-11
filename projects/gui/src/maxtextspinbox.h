#ifndef MAXTEXTSPINBOX_H
#define MAXTEXTSPINBOX_H

#include <QSpinBox>


// A spin box that shows a text at its maximum (as specialValueText does at the minimum)
class MaxTextSpinBox : public QSpinBox
{
public:
	explicit MaxTextSpinBox(QWidget* parent = nullptr)
		: QSpinBox(parent)
	{}

	// Call before setting the value: the shown text isn't refreshed
	void setMaxValueText(const QString& text)
	{
		m_maxValueText = text;
	}

protected:
	QString textFromValue(int value) const override
	{
		return (value == maximum() && !m_maxValueText.isEmpty()) ? m_maxValueText : QSpinBox::textFromValue(value);
	}

	int valueFromText(const QString& text) const override
	{
		return (!m_maxValueText.isEmpty() && text.compare(m_maxValueText, Qt::CaseInsensitive) == 0) ? maximum() : QSpinBox::valueFromText(text);
	}

	QValidator::State validate(QString& text, int& pos) const override
	{
		if (!m_maxValueText.isEmpty() && !text.isEmpty() && m_maxValueText.startsWith(text, Qt::CaseInsensitive))
			return (text.size() == m_maxValueText.size()) ? QValidator::Acceptable : QValidator::Intermediate;
		return QSpinBox::validate(text, pos);
	}

private:
	QString m_maxValueText;
};

#endif // MAXTEXTSPINBOX_H
