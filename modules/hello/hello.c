#include <linux/module.h>
#include <linux/init.h>
#include <linux/moduleparam.h>

static int count = 1;
module_param(count, int, 0644);
MODULE_PARM_DESC(count, "How many times to greet");

static char *name = "world";
module_param(name, charp, 0444);
MODULE_PARM_DESC(name, "Who to greet");


static int __init hello_init(void) {
    int i;

    pr_debug("hello: init with count=%d name=%s\n", count, name);
	for (i = 0; i < count; i++)
		pr_info("hello: hello, %s (%d)\n", name, i + 1);

	return 0;
}

static void __exit hello_exit(void) {
    pr_info("hello: goodbye, %s\n", name);
}

module_init(hello_init);
module_exit(hello_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Shiddeshwaran S");
MODULE_DESCRIPTION("Hello world");