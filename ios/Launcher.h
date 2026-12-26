#pragma once
#import <UIKit/UIKit.h>

/* The screen before the game, in a window over it. It gets the game's files if the app does not carry them (a zip or
 * folder), connects the zip a game is played from, and calls start on the main queue when the player starts the game. */
void daisy_launch(UIViewController *host, NSURL *root, dispatch_block_t start);
/* Where there are several games, the way back to them; the screen then has a button for it. NULL otherwise. */
extern void (^daisy_launch_back)(void);
/* The bundle lists its game files instead of carrying them. */
BOOL daisy_external_data(void);
