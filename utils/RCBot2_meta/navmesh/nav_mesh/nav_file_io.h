#ifndef NAV_FILE_IO_H
#define NAV_FILE_IO_H

#include <cstddef>
#include <limits>
#include <vector>

namespace NavFileIO
{

// Reads a file through the engine file-handle API into plugin-owned storage so
// no CUtlBuffer memory is allocated in one DLL and freed in another (Windows
// heap corruption 0xC0000374 when CRT/allocators differ across modules).
// When appendNullTerminator is true, outData includes one trailing '\0' byte
// after outPayloadSize bytes of file data.
template <typename FileSystemT>
bool ReadFileBytes( FileSystemT *fs, const char *filename, const char *pathID,
	std::vector<unsigned char> &outData, int *outPayloadSize = nullptr,
	bool appendNullTerminator = false )
{
	outData.clear();
	if ( outPayloadSize )
	{
		*outPayloadSize = 0;
	}

	if ( !fs || !filename )
	{
		return false;
	}

	auto handle = fs->Open( filename, "rb", pathID );
	if ( !handle )
	{
		return false;
	}

	const unsigned int fileSize = fs->Size( handle );
	const unsigned int maxAllowed = static_cast<unsigned int>(
		(std::numeric_limits<int>::max)() - ( appendNullTerminator ? 1 : 0 ) );
	if ( fileSize > maxAllowed )
	{
		fs->Close( handle );
		return false;
	}

	const int targetBytes = static_cast<int>( fileSize );
	outData.resize( static_cast<std::size_t>( fileSize ) + ( appendNullTerminator ? 1u : 0u ) );

	int totalRead = 0;
	while ( totalRead < targetBytes )
	{
		const int got = fs->Read( outData.data() + totalRead, targetBytes - totalRead, handle );
		if ( got <= 0 )
		{
			break;
		}
		totalRead += got;
	}
	fs->Close( handle );

	if ( totalRead != targetBytes )
	{
		outData.clear();
		return false;
	}

	if ( appendNullTerminator )
	{
		outData[static_cast<std::size_t>( targetBytes )] = '\0';
	}
	if ( outPayloadSize )
	{
		*outPayloadSize = targetBytes;
	}
	return true;
}

// Preserves CNavMesh lookup order: loose MOD .nav first, then BSP-embedded
// map-named .nav, then BSP-embedded special embed name.
template <typename FileSystemT>
bool ReadNavFileWithFallback( FileSystemT *fs, const char *filename,
	const char *embeddedFilename, std::vector<unsigned char> &outData,
	bool *pNavDataFromBSP = nullptr )
{
	if ( pNavDataFromBSP )
	{
		*pNavDataFromBSP = false;
	}

	if ( ReadFileBytes( fs, filename, "MOD", outData ) )
	{
		return true;
	}

	if ( ReadFileBytes( fs, filename, "BSP", outData ) ||
		( embeddedFilename && ReadFileBytes( fs, embeddedFilename, "BSP", outData ) ) )
	{
		if ( pNavDataFromBSP )
		{
			*pNavDataFromBSP = true;
		}
		return true;
	}

	return false;
}

// Writes plugin-owned bytes through the engine file-handle API instead of
// passing a CUtlBuffer across the DLL boundary.
template <typename FileSystemT>
bool WriteFileBytes( FileSystemT *fs, const char *filename, const char *pathID,
	const void *data, int numBytes )
{
	if ( !fs || !filename || numBytes < 0 || ( numBytes > 0 && !data ) )
	{
		return false;
	}

	auto handle = fs->Open( filename, "wb", pathID );
	if ( !handle )
	{
		return false;
	}

	int totalWritten = 0;
	const unsigned char *bytes = static_cast<const unsigned char *>( data );
	while ( totalWritten < numBytes )
	{
		const int wrote = fs->Write( bytes + totalWritten, numBytes - totalWritten, handle );
		if ( wrote <= 0 )
		{
			break;
		}
		totalWritten += wrote;
	}
	fs->Close( handle );
	return totalWritten == numBytes;
}

} // namespace NavFileIO

#endif // NAV_FILE_IO_H
