#pragma once
#import <UIKit/UIKit.h>

/* Calls start on the main queue once <root>/data holds the game: at once for an app that bundles its files or already has
 * them, else after the player supplies a zip or folder. */
void daisy_with_game_files(UIViewController *host, NSURL *root, dispatch_block_t start);
/* The bundle lists its game files instead of carrying them. */
BOOL daisy_external_data(void);
