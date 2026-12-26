/* The app that holds many games: the list of them, how one gets in, and which one runs (runtime/game_library.h).
 *
 * A package is a zip named <game>.transplant that tools/build_library.py makes. It holds what a build of that game has in
 * its app: Info.plist, resources, and the translated game as game.dylib, which nobody has signed. The app unpacks it, signs
 * the library with the player's certificate (ios/GameSign.h) and loads it when the game is chosen. The touch controls and
 * other settings of the app are shared; launch options, resolution and frame rate are each game's own. */
#pragma once
#import <UIKit/UIKit.h>

/* Shows the list over the window. chosen: on the main queue, once a game is loaded and the runtime knows it. */
void daisy_library(UIWindow *over, dispatch_block_t chosen);
/* Where the chosen game keeps its files and saves. */
NSURL *daisy_library_root(void);
