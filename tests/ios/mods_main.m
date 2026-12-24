#import "Mods.h"
#include "ModFS.h"
#include <assert.h>
#include <unistd.h>

static NSString *readText(NSString *path) {
    return [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
}
static NSString *resolve(const char *input) {
    char *out = daisy_mod_path(input);
    NSString *s = out ? @(out) : nil;
    free(out);
    return s;
}
int main(int argc, char **argv) {
    @autoreleasepool {
        NSURL *root = [NSURL fileURLWithPath:@(argv[1]) isDirectory:YES];
        DaisyMods *m = [[DaisyMods alloc] initWithRoot:root];
        NSError *e = nil;
        if (!strcmp(argv[2], "--inbox")) {
            NSURL *docs = [NSURL fileURLWithPath:@(argv[3]) isDirectory:YES];
            NSArray<NSURL *> *files = [m pendingArchivesInDocuments:docs error:&e];
            if (!files) { NSLog(@"%@", e); return 1; }
            if (argc == 5) {
                NSURL *chosen = [docs URLByAppendingPathComponent:@(argv[4])];
                NSString *uid = [m installLocal:chosen error:&e];
                if (!uid) { NSLog(@"%@", e); return 2; }
                assert(!m.order.count);
                m = [[DaisyMods alloc] initWithRoot:root];
                assert(m.installed[uid] && !m.order.count);
                files = [m pendingArchivesInDocuments:docs error:&e];
                assert(files);
            }
            for (NSURL *file in files) fprintf(stderr, "pending %s\n",file.lastPathComponent.UTF8String);
            return 0;
        }
        NSString *a = [m install:[NSURL fileURLWithPath:@(argv[2])] error:&e];
        if (argc == 3) {
            if (!a) { NSLog(@"%@", e); return 1; }
            if (m.installed[a][@"blocked"]) {
                assert(![m setOrder:@[a] error:&e]);
                NSLog(@"%@",e);
                return 2;
            }
            return 0;
        }
        NSString *b = [m install:[NSURL fileURLWithPath:@(argv[3])] error:&e];
        assert(a && b && !m.order.count);
        assert(!chdir([root URLByAppendingPathComponent:@"data"].fileSystemRepresentation));
        assert([m mount:&e] && !resolve("Art/Tree.bin"));
        NSArray *order = @[a,b];
        assert([m setOrder:order error:&e]);
        assert([m.conflicts[b] containsObject:@"art/tree.bin"]);
        assert([m selectProfile:@"Alternate" create:YES error:&e]);
        assert([m setOrder:order.reverseObjectEnumerator.allObjects error:&e]);
        m = [[DaisyMods alloc] initWithRoot:root];
        assert([m.profile isEqual:@"Alternate"] && [m mount:&e]);
        assert([readText(resolve(".\\ART\\TREE.bin")) isEqual:@"B"]);
        assert([m selectProfile:@"Default" create:NO error:&e] && [m mount:&e]);
        NSString *dest = resolve("aRt/tree.BIN");
        assert([readText(dest) isEqual:@"mod A"]);
        assert([readText(resolve("ART/new/assets.txt")) isEqual:@"new"]);
        assert(!resolve("../data-old/art/tree.bin"));
        assert(!resolve("save.dat") && !resolve("changed.ini") && !resolve("deleted.dat"));
        assert(!resolve("link/outside"));
        struct stat st;
        assert(!daisy_mod_stat("ART/tree.bin",&st) && st.st_size == 5);
        DaisyModDir *d = daisy_mod_open("ART");
        assert(d);
        int tree = 0, added = 0, original = 0;
        struct dirent *de;
        while ((de = daisy_mod_next(d))) {
            if (!strcasecmp(de->d_name,"tree.bin")) tree++;
            if (!strcasecmp(de->d_name,"new")) added++;
            if (!strcasecmp(de->d_name,"original")) original++;
        }
        daisy_mod_close(d);
        assert(tree==1 && added==1 && original==1);
        assert([@"new content" writeToFile:dest atomically:NO encoding:NSUTF8StringEncoding error:&e]);
        assert([readText(@"Art/Tree.bin") isEqual:@"original"]);
        assert([m mount:&e] && [readText(dest) isEqual:@"mod A"]);
        assert([m remove:a error:&e] && [readText(dest) isEqual:@"mod A"]);
        assert([m mount:&e] && [readText(resolve("Art/tree.bin")) isEqual:@"B"]);
        assert([m setOrder:@[] error:&e] && [m mount:&e] && !resolve("Art/Tree.bin"));
        assert([readText(@"Art/Tree.bin") isEqual:@"original"]);
        assert([m deleteProfile:@"Alternate" error:&e]);
    }
    return 0;
}
