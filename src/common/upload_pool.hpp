#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace gpu
{
/// Upload memory for CommandBuffer::UploadImage. Creating and destroying an upload buffer costs far more
/// than filling it with a texture mip, so the uploads share mapped pages. A command buffer keeps the
/// pages it copies from; the last one to go returns a page to the pool.
template <class Resource>
class UploadPool
{
public:
    static constexpr uint64_t kPageSize = 8ull << 20;

    struct Page
    {
        /// A mapped upload buffer of kPageSize bytes. The page stays mapped as long as it exists.
        Resource resource;
        uint8_t* data = nullptr;
        uint64_t used = 0;
    };
    using PagePtr = std::shared_ptr<Page>;

    struct Allocation
    {
        PagePtr page;
        uint64_t offset = 0;
        uint8_t* data = nullptr;
    };

    explicit UploadPool(std::function<std::unique_ptr<Page>()> create_page) : create_page_(std::move(create_page)) {}
    UploadPool(UploadPool const&) = delete;
    UploadPool& operator=(UploadPool const&) = delete;

    /// size is at most kPageSize, alignment a power of two.
    Allocation Allocate(uint64_t size, uint64_t alignment)
    {
        if (size > kPageSize)
        {
            throw std::runtime_error("UploadPool::Allocate: allocation does not fit into a page");
        }

        if (current_page_ && current_page_.use_count() == 1)
        {
            // No command buffer copies from the page anymore.
            current_page_->used = 0;
        }

        uint64_t offset = current_page_ ? (current_page_->used + alignment - 1) & ~(alignment - 1) : 0;
        if (!current_page_ || offset + size > kPageSize)
        {
            current_page_ = AcquirePage();
            offset = 0;
        }

        current_page_->used = offset + size;
        return {current_page_, offset, current_page_->data + offset};
    }

private:
    PagePtr AcquirePage()
    {
        std::unique_ptr<Page> page;
        if (!free_pages_.empty())
        {
            page = std::move(free_pages_.back());
            free_pages_.pop_back();
            page->used = 0;
        }
        else
        {
            page = create_page_();
        }

        return PagePtr(page.release(), [this](Page* released) { ReleasePage(std::unique_ptr<Page>(released)); });
    }

    void ReleasePage(std::unique_ptr<Page> page)
    {
        if (free_pages_.size() < kMaxFreePages)
        {
            free_pages_.push_back(std::move(page));
        }
    }

private:
    /// A mapped page takes address space, which a 32-bit process is short of: keep only a few unused ones.
    static constexpr size_t kMaxFreePages = 2;

    std::function<std::unique_ptr<Page>()> create_page_;
    std::vector<std::unique_ptr<Page>> free_pages_;
    /// The page being filled. Declared last: releasing it needs free_pages_.
    PagePtr current_page_;
};

}  // namespace gpu
