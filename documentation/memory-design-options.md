# 内存池与系统分配

`MemoryPool` 实例拥有各尺寸档的存储。Work 节点与协程帧通过全局对象 `tfl::default_memory_pool` 申请和归还原始内存。下表列出各入口的大小、对齐与生命周期约定。

| 入口 | 申请 | 归还与回收 |
| --- | --- | --- |
| `BlockPool<N>` | 构造时指定每块的字节数、每个 slab 的块数和对齐，之后调用 `pool.allocate()` | 静态 `deallocate(p)` 从块头定位原桶。池析构时释放其持有的所有 slab。 |
| `MemoryPool<Policy, N, SlabSize>` | `pool.allocate(size, align)` 或 `pool.allocate<Size, Align>()`。单尺寸策略还提供无参 `pool.allocate()`。 | 同一池类型的静态 `deallocate` 接受匹配的原始地址、尺寸和对齐。单尺寸策略的 `deallocate(p)` 可归还默认对齐、档内容量范围的块。 |
| `ObjectPool<T, N, BlocksPerSlab>` | `pool.create(args...)` 申请存储并原位构造 `T` | 通过该实例的 `pool.destroy(p)` 析构对象并归还块。构造或析构抛出异常时也会归还已取得的块。 |
| `SystemAllocator` | 静态 `allocate` 提供运行时和模板两种带尺寸接口，过对齐请求使用对齐版系统分配 | 对应的 `deallocate` 直接释放系统存储，`capacity(size, align)` 等于请求尺寸。 |

## 尺寸与对齐

`DefaultMemoryPool` 是 `MemoryPool<>` 的类型别名。其默认策略为 `HybridSizeClass<16, 256, 65536, 4>`，到 256 字节为止按 16 字节递增，随后每次翻倍分为四档，最大档为 64 KiB。小于等于默认 new 对齐的非零档内请求进入最小可容纳档。例如，37 字节请求可写入 48 字节。超出最大档或要求更高对齐的请求交给 `SystemAllocator`，容量等于请求尺寸。[尺寸映射](../taskflowlite/core/size_class.hpp) · [系统分配器](../taskflowlite/core/system_allocator.hpp)

`allocate(size, align)` 先检查对齐是否为正的二次幂。对齐合法时，零字节请求返回空指针。分配失败或对齐非法时，启用异常的构建抛出 `std::bad_alloc`，禁用异常的构建终止。模板接口在编译期约束对齐。归还空指针是空操作。[分配与容量接口](../taskflowlite/core/memory_pool.hpp)

```cpp
#include <taskflowlite/core/memory_pool.hpp>

void example() {
    tfl::MemoryPool<> pool;
    void* p = pool.allocate<37>();
    tfl::MemoryPool<>::deallocate(p, 37);
}
```

## 桶与 slab 的生命周期

每个尺寸档默认有 8 个桶。构造时为每档的 0 号桶分配首个 slab，其余桶在首次需要时扩容。默认的 16 KiB 是每个 slab 的对齐后用户存储目标，实际分配还包含块头和填充，每个 slab 至少容纳一块。构造中途失败时，已经构造的尺寸档释放各自的 slab。[MemoryPool](../taskflowlite/core/memory_pool.hpp)

分配线程按线程索引选择桶，在桶锁内取块。任意线程均可根据块头把块发布到原桶的原子归还链。分配端在本地空闲链耗尽时接管归还链。若仍无块可用，它在锁外申请新 slab，再持锁复查。复查时如果已有块可用，就使用该块，并释放此时多余的新 slab。已经挂入桶的 slab 保留至实例析构。调用方须先结束并发访问、销毁活动对象并归还所有块。[BlockPool](../taskflowlite/core/block_pool.hpp) · [ObjectPool](../taskflowlite/core/object_pool.hpp)

## 全局开关

默认配置 `TFL_ENABLE_GLOBAL_MEMORY_POOL=1` 使全局入口使用一个 `DefaultMemoryPool` 实例。设为 0 时，该入口的类型为 `const SystemAllocator`，Work 节点和协程帧直接使用系统分配。两种配置下，显式构造的 `MemoryPool`、`BlockPool` 和 `ObjectPool` 均保持各自的池化行为。所有翻译单元须使用一致配置。静态对象使用全局池时，其分配与归还须落在池的生命周期内。[全局入口](../taskflowlite/core/memory_pool.hpp) · [Work](../taskflowlite/core/work.hpp) · [协程帧](../taskflowlite/core/coro_task.hpp)

[尺寸边界与跨线程归还测试](../test/test_memory_pool.cpp)覆盖两种全局配置。[故障注入测试](../test/core_allocation_failure.cpp)覆盖构造回滚和扩容失败时的并发归还。[内存池基准](../benchmarks/README.md)在多个线程间共享显式池实例，比较本地归还、跨线程交接和桶争用。
