#include "navmesh/nav_mesh/nav_file_io.h"

#include <cassert>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace
{

struct MockHandle
{
	std::string key;
	std::size_t pos = 0;
	bool writing = false;
	bool closed = false;
};

struct MockFileSystem
{
	std::map<std::pair<std::string, std::string>, std::vector<unsigned char>> files;
	std::map<std::pair<std::string, std::string>, unsigned int> sizeOverrides;
	std::vector<std::pair<std::string, std::string>> openLog;
	int maxChunk = 0; // 0 = unlimited
	bool failWriteAfterFirstChunk = false;
	bool truncateReadAfterFirstChunk = false;
	int openHandles = 0;

	MockHandle *Open( const char *filename, const char *mode, const char *pathID )
	{
		const std::string name = filename ? filename : "";
		const std::string path = pathID ? pathID : "";
		openLog.emplace_back( name, path );

		if ( mode && std::strcmp( mode, "wb" ) == 0 )
		{
			files[{ name, path }].clear();
			++openHandles;
			return new MockHandle{ name + "|" + path, 0, true, false };
		}

		if ( files.find( { name, path } ) == files.end() &&
			sizeOverrides.find( { name, path } ) == sizeOverrides.end() )
		{
			return nullptr;
		}
		++openHandles;
		return new MockHandle{ name + "|" + path, 0, false, false };
	}

	std::pair<std::string, std::string> SplitKey( const std::string &key ) const
	{
		const std::size_t bar = key.find( '|' );
		return { key.substr( 0, bar ), key.substr( bar + 1 ) };
	}

	unsigned int Size( MockHandle *h )
	{
		assert( h && !h->closed );
		const auto k = SplitKey( h->key );
		const auto ov = sizeOverrides.find( k );
		if ( ov != sizeOverrides.end() )
		{
			return ov->second;
		}
		return static_cast<unsigned int>( files[k].size() );
	}

	int Read( void *output, int size, MockHandle *h )
	{
		assert( h && !h->closed && !h->writing );
		const auto &buf = files[SplitKey( h->key )];
		if ( h->pos >= buf.size() || size <= 0 )
		{
			return 0;
		}
		if ( truncateReadAfterFirstChunk && h->pos > 0 )
		{
			return 0;
		}
		std::size_t avail = buf.size() - h->pos;
		std::size_t toRead = static_cast<std::size_t>( size );
		if ( toRead > avail )
		{
			toRead = avail;
		}
		if ( maxChunk > 0 && toRead > static_cast<std::size_t>( maxChunk ) )
		{
			toRead = static_cast<std::size_t>( maxChunk );
		}
		std::memcpy( output, buf.data() + h->pos, toRead );
		h->pos += toRead;
		return static_cast<int>( toRead );
	}

	int Write( const void *input, int size, MockHandle *h )
	{
		assert( h && !h->closed && h->writing );
		if ( size <= 0 )
		{
			return 0;
		}
		if ( failWriteAfterFirstChunk && h->pos > 0 )
		{
			return 0;
		}
		std::size_t toWrite = static_cast<std::size_t>( size );
		if ( maxChunk > 0 && toWrite > static_cast<std::size_t>( maxChunk ) )
		{
			toWrite = static_cast<std::size_t>( maxChunk );
		}
		auto &buf = files[SplitKey( h->key )];
		const unsigned char *bytes = static_cast<const unsigned char *>( input );
		buf.insert( buf.end(), bytes, bytes + toWrite );
		h->pos += toWrite;
		return static_cast<int>( toWrite );
	}

	void Close( MockHandle *h )
	{
		assert( h && !h->closed );
		h->closed = true;
		--openHandles;
		delete h;
	}
};

std::vector<unsigned char> Bytes( const char *s )
{
	return std::vector<unsigned char>( s, s + std::strlen( s ) );
}

void TestReadTextAndChunked()
{
	MockFileSystem fs;
	fs.files[{ "NavPlace.db", "GAME" }] = Bytes( "Mid\r\nNorth\n" );
	fs.maxChunk = 3;

	std::vector<unsigned char> data = Bytes( "stale" );
	int payload = -1;
	assert( NavFileIO::ReadFileBytes( &fs, "NavPlace.db", "GAME", data, &payload, true ) );
	assert( fs.openHandles == 0 );
	assert( payload == 11 );
	assert( data.size() == 12 );
	assert( data[11] == '\0' );
	assert( std::strcmp( reinterpret_cast<const char *>( data.data() ), "Mid\r\nNorth\n" ) == 0 );
}

void TestReadEmptyAndFailurePaths()
{
	MockFileSystem fs;
	fs.files[{ "empty.db", "GAME" }] = {};

	std::vector<unsigned char> data = Bytes( "stale" );
	int payload = -1;
	assert( NavFileIO::ReadFileBytes( &fs, "empty.db", "GAME", data, &payload, true ) );
	assert( fs.openHandles == 0 );
	assert( payload == 0 );
	assert( data.size() == 1 && data[0] == '\0' );

	// Short read fails and clears output.
	fs.files[{ "short.nav", "MOD" }] = Bytes( "abcdef" );
	fs.maxChunk = 2;
	fs.truncateReadAfterFirstChunk = true;
	assert( !NavFileIO::ReadFileBytes( &fs, "short.nav", "MOD", data, &payload, false ) );
	assert( fs.openHandles == 0 );
	assert( data.empty() );
	assert( payload == 0 );

	// Oversized file fails safely without allocating.
	fs.truncateReadAfterFirstChunk = false;
	fs.sizeOverrides[{ "huge.nav", "MOD" }] = static_cast<unsigned int>( (std::numeric_limits<int>::max)() );
	assert( !NavFileIO::ReadFileBytes( &fs, "huge.nav", "MOD", data, &payload, true ) );
	assert( fs.openHandles == 0 );
	assert( data.empty() );
}

void TestNavLookupOrder()
{
	// 1. Loose MOD file wins over BSP files.
	{
		MockFileSystem fs;
		fs.files[{ "maps/con_district402.nav", "MOD" }] = Bytes( "MOD_NAV" );
		fs.files[{ "maps/con_district402.nav", "BSP" }] = Bytes( "BSP_NAV" );
		fs.files[{ "maps/embed.nav", "BSP" }] = Bytes( "EMBED_NAV" );

		std::vector<unsigned char> out;
		bool fromBsp = true;
		assert( NavFileIO::ReadNavFileWithFallback(
			&fs, "maps/con_district402.nav", "maps/embed.nav", out, &fromBsp ) );
		assert( !fromBsp );
		assert( out == Bytes( "MOD_NAV" ) );
		assert( fs.openLog.size() == 1 );
		assert( fs.openLog[0] == std::make_pair( std::string( "maps/con_district402.nav" ), std::string( "MOD" ) ) );
		assert( fs.openHandles == 0 );
	}

	// 2. Map-named BSP nav wins over embed.nav when MOD is absent.
	{
		MockFileSystem fs;
		fs.files[{ "maps/con_district402.nav", "BSP" }] = Bytes( "BSP_NAV" );
		fs.files[{ "maps/embed.nav", "BSP" }] = Bytes( "EMBED_NAV" );

		std::vector<unsigned char> out;
		bool fromBsp = false;
		assert( NavFileIO::ReadNavFileWithFallback(
			&fs, "maps/con_district402.nav", "maps/embed.nav", out, &fromBsp ) );
		assert( fromBsp );
		assert( out == Bytes( "BSP_NAV" ) );
		assert( fs.openLog.size() == 2 );
		assert( fs.openLog[0] == std::make_pair( std::string( "maps/con_district402.nav" ), std::string( "MOD" ) ) );
		assert( fs.openLog[1] == std::make_pair( std::string( "maps/con_district402.nav" ), std::string( "BSP" ) ) );
		assert( fs.openHandles == 0 );
	}

	// 3. Special embed.nav in BSP is tried last.
	{
		MockFileSystem fs;
		fs.files[{ "maps/embed.nav", "BSP" }] = Bytes( "EMBED_NAV" );

		std::vector<unsigned char> out;
		bool fromBsp = false;
		assert( NavFileIO::ReadNavFileWithFallback(
			&fs, "maps/con_glycencity.nav", "maps/embed.nav", out, &fromBsp ) );
		assert( fromBsp );
		assert( out == Bytes( "EMBED_NAV" ) );
		assert( fs.openLog.size() == 3 );
		assert( fs.openLog[2] == std::make_pair( std::string( "maps/embed.nav" ), std::string( "BSP" ) ) );
		assert( fs.openHandles == 0 );
	}

	// 4. All missing returns false and leaves fromBsp false.
	{
		MockFileSystem fs;
		std::vector<unsigned char> out = Bytes( "old" );
		bool fromBsp = true;
		assert( !NavFileIO::ReadNavFileWithFallback(
			&fs, "maps/missing.nav", "maps/embed.nav", out, &fromBsp ) );
		assert( !fromBsp );
		assert( out.empty() );
		assert( fs.openLog.size() == 3 );
		assert( fs.openHandles == 0 );
	}
}

void TestWriteFileBytes()
{
	MockFileSystem fs;
	fs.maxChunk = 4;
	const std::vector<unsigned char> payload = Bytes( "0123456789" );

	assert( NavFileIO::WriteFileBytes( &fs, "maps/test.nav", "MOD", payload.data(), static_cast<int>( payload.size() ) ) );
	assert( fs.openHandles == 0 );
	const std::pair<std::string, std::string> writtenKey( "maps/test.nav", "MOD" );
	assert( fs.files[writtenKey] == payload );

	fs.failWriteAfterFirstChunk = true;
	assert( !NavFileIO::WriteFileBytes( &fs, "maps/fail.nav", "MOD", payload.data(), static_cast<int>( payload.size() ) ) );
	assert( fs.openHandles == 0 );
}

} // namespace

int main()
{
	TestReadTextAndChunked();
	TestReadEmptyAndFailurePaths();
	TestNavLookupOrder();
	TestWriteFileBytes();
	return 0;
}
