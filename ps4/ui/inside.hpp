// SPDX-License-Identifier: GPL-3.0-or-later
// Dcord as a part of another app of the PS4, for home screens: the console keeps only one app of this kind
// open, so Dcord as an app of its own ends when the home screen comes back, and the call with it. Here it
// has a thread in the other app instead. It borrows the screen and the controller, and while it does not
// have them the call goes on.
//
// make inside: build/inside/dcord.o to link with, and build/inside/assets, the folder with its files.
#pragma once

namespace dcord
{

struct Host
{
    int video = -1;         // its handle of libSceVideoOut
    int first_picture = 2;  // from this number on, four pictures of that handle are free
    int pad = -1, user = 0; // its controller, and whose it is
    const char *assets = ""; // the folder with Dcord's files: fonts, art, audio, ingame.z, ingame.txt
    const char *name = "";   // of the other app, as people know it
};

// Dcord takes the screen and the controller. From here until shown() is false the host sends no picture and
// reads no button. The first call also starts Dcord, which takes a second.
void show(const Host &host);
bool shown();
void hide(); // takes them back

struct Now
{
    bool started = false, failed = false; // failed: it ended and does not come back; the log says why
    bool call = false;
    int unread = 0;
};
Now now();

} // namespace dcord
