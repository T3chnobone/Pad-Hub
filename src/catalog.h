// Pad Hub games on GitHub: the owner's repositories that publish a Windows build as a
// release zip. Repositories tagged with the topic "pad-hub" are listed as compatible
// (first); installing downloads the latest release into games\<repo>\ next to Pad Hub.
#pragma once
#include <string>
#include <vector>

namespace Catalog
{
	struct Entry
	{
		std::string repo;        // "Owner/Name"
		std::string name;        // shown name
		std::string about;       // repository description
		std::string version;     // latest release tag
		std::string zipUrl;      // its Windows zip
		bool compatible = false; // tagged "pad-hub"
		bool installed = false;  // already installed (games folder next to Pad Hub)
	};
	void Refresh();                                         // in the background
	bool Results( std::vector<Entry> &out, std::string &note );   // true once finished
	void Install( int i );                                  // download and unpack in the background
	// 0 nothing, 1 installing, 2 done (exe set), 3 failed (note set)
	int InstallState( std::string &note, std::wstring &exe, std::string &name );
	void ClearInstall();
}
