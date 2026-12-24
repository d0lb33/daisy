#pragma once
#import <UIKit/UIKit.h>
UIViewController *daisy_mod_controller(NSURL *root);
void daisy_mod_launch(UIViewController *host, NSURL *root, dispatch_block_t start);
