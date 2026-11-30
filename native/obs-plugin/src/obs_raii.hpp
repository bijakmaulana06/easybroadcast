#pragma once
#include <obs-frontend-api.h>
#include <obs.h>

#include <utility>

namespace eb::obs {

struct ObsBfreeDeleter {
    void operator()(char* p) const noexcept {
        if (p != nullptr) {
            bfree(p);
        }
    }
};

class ObsSourceRef {
public:
    ObsSourceRef() = default;
    explicit ObsSourceRef(obs_source_t* s) noexcept : ptr_(s) {}
    ~ObsSourceRef() { reset(); }
    ObsSourceRef(const ObsSourceRef&) = delete;
    ObsSourceRef& operator=(const ObsSourceRef&) = delete;
    ObsSourceRef(ObsSourceRef&& o) noexcept : ptr_(std::exchange(o.ptr_, nullptr)) {}
    ObsSourceRef& operator=(ObsSourceRef&& o) noexcept {
        if (this != &o) {
            reset();
            ptr_ = std::exchange(o.ptr_, nullptr);
        }
        return *this;
    }

    obs_source_t* get() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }
    void reset(obs_source_t* p = nullptr) noexcept {
        if (ptr_ != nullptr) {
            obs_source_release(ptr_);
        }
        ptr_ = p;
    }

private:
    obs_source_t* ptr_ = nullptr;
};

class ObsOutputRef {
public:
    ObsOutputRef() = default;
    explicit ObsOutputRef(obs_output_t* o) noexcept : ptr_(o) {}
    ~ObsOutputRef() {
        if (ptr_ != nullptr) {
            obs_output_release(ptr_);
        }
    }
    ObsOutputRef(const ObsOutputRef&) = delete;
    ObsOutputRef& operator=(const ObsOutputRef&) = delete;

    obs_output_t* get() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    obs_output_t* ptr_ = nullptr;
};

class ObsDataRef {
public:
    ObsDataRef() = default;
    explicit ObsDataRef(obs_data_t* d) noexcept : ptr_(d) {}
    ~ObsDataRef() {
        if (ptr_ != nullptr) {
            obs_data_release(ptr_);
        }
    }
    ObsDataRef(const ObsDataRef&) = delete;
    ObsDataRef& operator=(const ObsDataRef&) = delete;

    obs_data_t* get() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    obs_data_t* ptr_ = nullptr;
};

class ObsPropertiesRef {
public:
    ObsPropertiesRef() = default;
    explicit ObsPropertiesRef(obs_properties_t* p) noexcept : ptr_(p) {}
    ~ObsPropertiesRef() {
        if (ptr_ != nullptr) {
            obs_properties_destroy(ptr_);
        }
    }
    ObsPropertiesRef(const ObsPropertiesRef&) = delete;
    ObsPropertiesRef& operator=(const ObsPropertiesRef&) = delete;

    obs_properties_t* get() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    obs_properties_t* ptr_ = nullptr;
};

class ObsSceneItemRef {
public:
    ObsSceneItemRef() = default;
    explicit ObsSceneItemRef(obs_sceneitem_t* item) noexcept : ptr_(item) {}
    ~ObsSceneItemRef() { reset(); }
    ObsSceneItemRef(const ObsSceneItemRef&) = delete;
    ObsSceneItemRef& operator=(const ObsSceneItemRef&) = delete;
    ObsSceneItemRef(ObsSceneItemRef&& o) noexcept : ptr_(std::exchange(o.ptr_, nullptr)) {}
    ObsSceneItemRef& operator=(ObsSceneItemRef&& o) noexcept {
        if (this != &o) {
            reset();
            ptr_ = std::exchange(o.ptr_, nullptr);
        }
        return *this;
    }

    obs_sceneitem_t* get() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }
    void reset(obs_sceneitem_t* p = nullptr) noexcept {
        if (ptr_ != nullptr) {
            obs_sceneitem_release(ptr_);
        }
        ptr_ = p;
    }

private:
    obs_sceneitem_t* ptr_ = nullptr;
};

class ObsFrontendSourceList {
public:
    ObsFrontendSourceList() = default;
    ~ObsFrontendSourceList() { obs_frontend_source_list_free(&list_); }
    ObsFrontendSourceList(const ObsFrontendSourceList&) = delete;
    ObsFrontendSourceList& operator=(const ObsFrontendSourceList&) = delete;

    obs_frontend_source_list* raw() noexcept { return &list_; }
    std::size_t size() const noexcept { return list_.sources.num; }
    obs_source_t* at(std::size_t i) const noexcept { return list_.sources.array[i]; }

private:
    obs_frontend_source_list list_{};
};

}  // namespace eb::obs
