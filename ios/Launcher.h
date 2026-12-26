#pragma once
#import <UIKit/UIKit.h>

/* The screen before the game, in a window over it. It gets the game's files if the app does not carry them (a zip or
 * folder), connects the zip a game is played from, and calls start on the main queue when the player starts the game. */
void daisy_launch(UIViewController *host, NSURL *root, dispatch_block_t start);
/* Where there are several games, the way back to them; the screen then has a button for it. NULL otherwise. */
extern void (^daisy_launch_back)(void);
/* The same from the settings sheet, also while the game runs. NULL where there is one game. */
extern void (^daisy_launch_home)(void);
/* The player pressed Play in the library: the screen shows only if the game's files need something first. */
extern BOOL daisy_launch_now;

/* What the screen is made of, for the library too. */
UIColor *daisy_field(UIImage *cover, UIColor **ink);      /* the cover's strongest colour, and black or white for the text on it */
UIColor *daisy_darker(UIColor *c, CGFloat by);
UIImage *daisy_mark(CGFloat side, UIColor *ink);
/* The bundle lists its game files instead of carrying them. */
BOOL daisy_external_data(void);
