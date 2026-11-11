/*
    This file is part of Cute Chess.
    Copyright (C) 2008-2018 Cute Chess authors

    Cute Chess is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Cute Chess is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Cute Chess.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "openingbook.h"
#include <QString>
#include <QFile>
#include <QByteArray>
#include <QDataStream>
#include <QtDebug>
#include <algorithm>
#include <new>
#include "pgngame.h"
#include "pgnstream.h"
#include "mersenne.h"

namespace {

/*! Compares entries (and keys) by key, for the binary search. */
struct KeyLess
{
	template<typename T>
	bool operator()(const T& a, quint64 key) const { return a.key < key; }
	template<typename T>
	bool operator()(quint64 key, const T& a) const { return key < a.key; }
	template<typename T>
	bool operator()(const T& a, const T& b) const { return a.key < b.key; }
};

} // namespace


QDataStream& operator>>(QDataStream& in, OpeningBook* book)
{
	while (in.status() == QDataStream::Ok)
	{
		quint64 key;
		OpeningBook::Entry entry = book->readEntry(in, &key);
		book->addEntry(entry, key);
	}

	return in;
}

QDataStream& operator<<(QDataStream& out, const OpeningBook* book)
{
	for (const auto& e : book->m_entries)
		book->writeEntry(e.key, e.entry, out);

	return out;
}

Chess::GenericMove OpeningBook::moveFromBits(quint16 pgMove)
{
	using Chess::Square;

	Square target((quint16)(pgMove << 13) >> 13, (quint16)(pgMove << 10) >> 13);
	Square source((quint16)(pgMove << 7) >> 13, (quint16)(pgMove << 4) >> 13);
	int promotion = (quint16)(pgMove << 1) >> 13;
	if (promotion > 0)
		promotion++;

	return Chess::GenericMove(source, target, promotion);
}

quint16 OpeningBook::moveToBits(const Chess::GenericMove& move)
{
	using Chess::Square;

	const Square& src = move.sourceSquare();
	const Square& trg = move.targetSquare();

	quint16 target = trg.file() | (trg.rank() << 3);
	quint16 source = (src.file() << 6) | (src.rank() << 9);
	quint16 promotion = 0;
	if (move.promotion() > 0)
		promotion = (move.promotion() - 1) << 12;

	return target | source | promotion;
}

Chess::GenericMove OpeningBook::Entry::move() const
{
	return OpeningBook::moveFromBits(pgMove);
}

OpeningBook::OpeningBook(AccessMode mode)
	: m_mode(mode)
{
}

OpeningBook::~OpeningBook()
{
}

OpeningBook::AccessMode OpeningBook::mode() const
{
	return m_mode;
}

qint64 OpeningBook::memorySize() const
{
	return static_cast<qint64>(m_entries.capacity() * sizeof(KeyEntry));
}

bool OpeningBook::read(const QString& filename)
{
	m_filename = filename;
	std::vector<KeyEntry>().swap(m_entries);
	{
		QFile file(filename);
		if (!file.open(QIODevice::ReadOnly))
			return false;

		if ((file.size() % entrySize()) != 0)
		{
			qWarning("Invalid size for opening book %s",
				 qUtf8Printable(filename));
			return false;
		}
	}

	if (m_mode == Disk)
		return true;

	return readToRam(filename);
}

bool OpeningBook::readToRam(const QString& filename)
{
	static_assert(sizeof(KeyEntry) == 16, "KeyEntry must be 16 bytes");

	QFile file(filename);
	if (!file.open(QIODevice::ReadOnly))
		return false;
	const qint64 step = entrySize();
	const qint64 n = file.size() / step;
	try
	{
		m_entries.reserve(static_cast<size_t>(n));
	}
	catch (const std::bad_alloc&)
	{
		qWarning("Not enough memory to load opening book %s, reading it from disk",
			 qUtf8Printable(filename));
		m_mode = Disk;
		return true;
	}

	// Read in chunks of 64K entries, so the peak memory is the size of the book
	const qint64 chunk_entries = 1 << 16;
	std::vector<char> buf(static_cast<size_t>(qMin(n, chunk_entries) * step));
	for (qint64 i = 0; i < n; )
	{
		const qint64 k = qMin(chunk_entries, n - i);
		const qint64 bytes = k * step;
		if (file.read(buf.data(), bytes) != bytes)
		{
			qWarning("Could not read opening book %s",
				 qUtf8Printable(filename));
			std::vector<KeyEntry>().swap(m_entries);
			return false;
		}
		for (qint64 j = 0; j < k; j++)
		{
			KeyEntry e;
			e.entry = entryFromBytes(buf.data() + j * step, &e.key);
			m_entries.push_back(e);
		}
		i += k;
	}

	// Book files are sorted by key; keep the file order of the moves of a position
	if (!std::is_sorted(m_entries.begin(), m_entries.end(), KeyLess()))
		std::stable_sort(m_entries.begin(), m_entries.end(), KeyLess());

	return !m_entries.empty();
}

OpeningBook::Entry OpeningBook::entryFromBytes(const char* data, quint64* key) const
{
	QByteArray bytes = QByteArray::fromRawData(data, entrySize());
	QDataStream in(bytes);
	return readEntry(in, key);
}

bool OpeningBook::write(const QString& filename) const
{
	QFile file(filename);
	if (!file.open(QIODevice::WriteOnly))
		return false;

	QDataStream out(&file);
	out << this;

	return true;
}

void OpeningBook::addEntry(const Entry& entry, quint64 key)
{
	auto range = std::equal_range(m_entries.begin(), m_entries.end(), key, KeyLess());
	for (auto it = range.first; it != range.second; ++it)
	{
		Entry& tmp = it->entry;
		if (tmp.pgMove == entry.pgMove)
		{
			tmp.weight += entry.weight;
			return;
		}
	}

	m_entries.insert(range.second, KeyEntry{ key, entry });
}

int OpeningBook::import(const PgnGame& pgn, int maxMoves)
{
	Q_ASSERT(maxMoves > 0);

	Chess::Side winner(pgn.result().winner());
	int loserMod = -1;
	quint16 weight = 1;
	maxMoves = qMin(maxMoves, pgn.moves().size());
	int ret = maxMoves;

	if (!winner.isNull())
	{
		loserMod = int(pgn.startingSide() == winner);
		weight = 2;
		ret = (ret - loserMod) / 2 + loserMod;
	}

	const QVector<PgnGame::MoveData>& moves = pgn.moves();
	for (int i = 0; i < maxMoves; i++)
	{
		// Skip the loser's moves
		if ((i % 2) != loserMod)
		{
			auto pg_move = moveToBits(moves.at(i).move);
			Entry entry = { pg_move, weight };
			addEntry(entry, moves.at(i).key);
		}
	}

	return ret;
}

int OpeningBook::import(PgnStream& in, int maxMoves)
{
	Q_ASSERT(maxMoves > 0);

	if (!in.isOpen())
		return 0;

	int moveCount = 0;
	while (in.status() == PgnStream::Ok)
	{
		PgnGame game;
		game.read(in, maxMoves);
		if (game.moves().isEmpty())
			break;

		moveCount += import(game, maxMoves);
	}

	return moveCount;
}

QList<OpeningBook::Entry> OpeningBook::entriesFromDisk(quint64 key) const
{
	QList<Entry> entries;
	QFile file(m_filename);
	if (!file.open(QIODevice::ReadOnly))
	{
		qWarning("Could not open book file %s",
			 qUtf8Printable(m_filename));
		return entries;
	}
	QDataStream in(&file);

	quint64 entryKey = 0;
	qint64 step = entrySize();
	qint64 n = file.size() / step;
	qint64 first = 0;
	qint64 last = n - 1;
	qint64 middle = (first + last) / 2;

	// Binary search
	while (first <= last)
	{
		qint64 pos = middle * step;
		file.seek(pos);
		Entry entry = readEntry(in, &entryKey);
		if (entryKey < key)
			first = middle + 1;
		else if (entryKey == key)
		{
			entries << entry;
			for (qint64 i = pos - step; i >= 0; i -= step)
			{
				file.seek(i);
				entry = readEntry(in, &entryKey);
				if (entryKey != key)
					break;
				entries << entry;
			}
			qint64 maxPos = (n - 1) * step;
			for (qint64 i = pos + step; i <= maxPos; i += step)
			{
				file.seek(i);
				entry = readEntry(in, &entryKey);
				if (entryKey != key)
					break;
				entries << entry;
			}
			return entries;
		}
		else
			last = middle - 1;
		middle = (first + last) / 2;
	}

	return entries;
}

QList<OpeningBook::Entry> OpeningBook::entries(quint64 key) const
{
	if (m_mode == Disk)
		return entriesFromDisk(key);

	QList<Entry> entries;
	auto range = std::equal_range(m_entries.begin(), m_entries.end(), key, KeyLess());
	for (auto it = range.first; it != range.second; ++it)
		entries << it->entry;
	return entries;
}

Chess::GenericMove OpeningBook::move(quint64 key) const
{
	Chess::GenericMove move;
	
	// There can be multiple entries/moves with the same key.
	// We need to find them all to choose the best one
	const auto entries = this->entries(key);
	if (entries.isEmpty())
		return move;
	
	// Calculate the total weight of all available moves
	int totalWeight = 0;
	for (const Entry& entry : entries)
		totalWeight += entry.weight;
	if (totalWeight <= 0)
		return move;

	// Pick a move randomly, with the highest-weighted move having
	// the highest probability of getting picked.
	int pick = Mersenne::random() % totalWeight;
	int currentWeight = 0;
	for (const Entry& entry : entries)
	{
		currentWeight += entry.weight;
		if (currentWeight > pick)
			return moveFromBits(entry.pgMove);
	}
	
	return move;
}
