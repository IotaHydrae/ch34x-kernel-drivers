# 工程提示词

按对话顺序记录的原文。

```text
了解一下这个工程
```

```text
先把driver目录里的文件拿到顶级，然后删掉driver目录
```

```text
把.c文件的前缀去掉，ch34x_mphsi_master_，Makefile 里的目标ko名字改成ch34x-mfd.ko
```

```text
头文件改成 ch34x.h，用 MFD 框架和 component 驱动重写
```

```text
移除掉这几个内核版本的兼容：
#if LINUX_VERSION_CODE >= KERNEL_VERSION(3, 17, 0)
#if LINUX_VERSION_CODE >= KERNEL_VERSION(3, 13, 0)
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 5, 0)
```
