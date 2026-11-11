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

#include "polyglotbook.h"
#include <QDataStream>
#include <QtEndian>


PolyglotBook::PolyglotBook(AccessMode mode)
	: OpeningBook(mode)
{
}

int PolyglotBook::entrySize() const
{
	return 16;
}

OpeningBook::Entry PolyglotBook::readEntry(QDataStream& in, quint64* key) const
{
	quint16 pgMove;
	quint16 weight;
	quint32 learn;
	
	// Read the data. No need to worry about endianess,
	// because QDataStream uses big-endian by default.
	in >> *key >> pgMove >> weight >> learn;
	
	return { pgMove, weight, learn };
}

OpeningBook::Entry PolyglotBook::entryFromBytes(const char* data, quint64* key) const
{
	// Big-endian, as in readEntry()
	*key = qFromBigEndian<quint64>(data);
	quint16 pgMove = qFromBigEndian<quint16>(data + 8);
	quint16 weight = qFromBigEndian<quint16>(data + 10);
	quint32 learn = qFromBigEndian<quint32>(data + 12);

	return { pgMove, weight, learn };
}

void PolyglotBook::writeEntry(quint64 key, const Entry& entry,
			      QDataStream& out) const
{
	quint16 pgMove = entry.pgMove;
	quint16 weight = entry.weight;
	quint32 learn = entry.learn;
	
	// Store the data. Again, big-endian is used by default.
	out << key << pgMove << weight << learn;
}
