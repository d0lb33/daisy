/* The app that holds many games: the library of them, how one gets in, and which one runs (runtime/game_library.h).
 *
 * A package is a zip named <game>.transplant that tools/build_library.py makes. It holds what a build of that game has in
 * its app: Info.plist, resources, and the translated game as game.dylib, which nobody has signed. The app unpacks it, signs
 * the library with the player's certificate (ios/GameSign.h) and loads it when the game is chosen. The touch controls and
 * other settings of the app are shared; launch options, resolution and frame rate are each game's own.
 *
 * The runtime runs one game in a process. While it runs, the player can go back to the library: the game is held as it is
 * when the app is in the background (runtime/Background.h), and Resume lets it go on. To play another one the app has to
 * close, because iOS lets no app start itself again; the other game then opens when the player opens Transplant. */
#pragma once
#import <UIKit/UIKit.h>

/* Shows the library over the window. chosen: on the main queue, once a game is loaded and the runtime knows it. */
void daisy_library(UIWindow *over, dispatch_block_t chosen);
void daisy_library_started(void);                   /* the chosen game runs from now on */
void daisy_library_pause(UIWindow *over);           /* holds it and shows the library */
void daisy_library_ended(NSString *how);            /* it is over by itself; daisy_library is called next */
void daisy_library_spent(void);                     /* it can not start a second time in this process */
/* Where the chosen game keeps its files and saves. */
NSURL *daisy_library_root(void);
void daisy_library_link(NSURL *url);                /* the app was opened with its own link */
UIImage *daisy_library_cover(void);                 /* the chosen game's */

// ---------------------------------------------------------------- between ios/Library.m and ios/LibraryUI.m

typedef NS_ENUM(int, DaisyGameState) { GameReady, GameNeedsFiles, GameDriveAway, GameNeedsUpdate };
@interface DaisyGame : NSObject
@property(nonatomic) NSURL *folder;                 /* its unpacked package; nil for a sample */
@property(nonatomic) NSString *name, *ident, *problem;
@property(nonatomic) UIImage *cover, *backdrop;     /* two by three with the name on it, and what fills the screen behind it */
@property(nonatomic) BOOL ownCover;                 /* the player chose it */
@property(nonatomic) BOOL ready;                    /* signed with the certificate that is kept now */
@property(nonatomic) BOOL external;                 /* its files come separately */
@property(nonatomic) DaisyGameState state;
@property(nonatomic) NSString *zip, *place;         /* the file it is played from, and the drive that is on, if any */
@property(nonatomic) NSDate *played;
@property(nonatomic, readonly) NSURL *root;
@property(nonatomic, readonly) NSUserDefaults *settings;
@property(nonatomic, readonly) BOOL sample;
@end

NSArray<DaisyGame *> *daisy_games(BOOL samples);                    /* the latest played first */
DaisyGameState daisy_game_state(DaisyGame *game);                   /* looks at its files; not on the main queue */
unsigned long long daisy_game_size(NSURL *folder);                  /* what a folder takes; not on the main queue */
BOOL daisy_game_add(NSURL *package, NSString **ident, NSError **error);
/* Moves a zip of the game's files into Documents and has the game play from it, or unpacks it if the zip cannot be played from.
 * sum: its SHA-256, kept so that the same one is not sent again (daisy_game_has). Not on the main queue. */
BOOL daisy_game_give(DaisyGame *game, NSURL *zip, NSString *name, NSString *sum, NSError **error);
BOOL daisy_game_has(DaisyGame *game, NSString *sum);
BOOL daisy_game_load(DaisyGame *game, NSError **error);             /* not on the main queue: signing takes time */
void daisy_game_remove(DaisyGame *game);                            /* the package; files and saves stay */
BOOL daisy_game_set_cover(DaisyGame *game, UIImage *cover);         /* nil: the package's own again */
UIImage *daisy_drawn_cover(NSString *name, BOOL lettered);          /* for a game without art */
NSString *daisy_running(void);                                      /* the game this process belongs to, or nil */
BOOL daisy_running_ended(void);
BOOL daisy_running_spent(void);
void daisy_library_begin(void), daisy_library_over(void);
