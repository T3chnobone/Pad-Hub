// Updates from the project's GitHub releases: check for a newer version, then download
// it, swap the files in and restart Pad Hub. Settings, games and covers are kept.
#pragma once
#include <string>

namespace Update
{
	enum State { IDLE, CHECKING, UP_TO_DATE, AVAILABLE, DOWNLOADING, READY, FAILED };
	const char *Version();          // this build
	void Check();                   // in the background
	void Install();                 // AVAILABLE only: download and unpack in the background
	State GetState();
	std::string Latest();           // newest release's version, once checked
	std::string Message();          // what to show (errors, notes)
	bool Restart();                 // READY: start the installer script; the caller then quits
}
