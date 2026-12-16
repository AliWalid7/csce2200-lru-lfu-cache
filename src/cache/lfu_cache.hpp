#ifndef A6_LFU_CACHE_HPP
#define A6_LFU_CACHE_HPP

#include "../structures/hash_table.hpp"
#include "../structures/doubly_linked_list.hpp"
#include "icache.hpp"

#include <cstddef>
#include <limits>
#include <string>

/*
 * Least Frequently Used (LFU) cache with LRU tie-breaking.
 *
 * Structure:
 *   - Frequency buckets form a doubly linked list sorted in ascending order.
 *   - Each bucket owns a DoublyLinkedList (head = MRU, tail = LRU).
 *   - HashTable<EntryLocation> maps each key directly to its list node and
 *     owning bucket for expected O(1) get, put, and remove.
 *   - firstBucket_ always points to the lowest-frequency non-empty bucket.
 */

class LFUCache : public ICache
{
private:
    struct FrequencyBucket
    {
        std::size_t frequency;
        FrequencyBucket *prev;
        FrequencyBucket *next;
        DoublyLinkedList entries;

        explicit FrequencyBucket(std::size_t f)
            : frequency(f), prev(nullptr), next(nullptr), entries() {}

        ~FrequencyBucket() = default;

        FrequencyBucket(const FrequencyBucket &) = delete;
        FrequencyBucket &operator=(const FrequencyBucket &) = delete;
    };

    struct EntryLocation
    {
        DoublyLinkedList::Node *entryNode;
        FrequencyBucket *bucket;

        EntryLocation(DoublyLinkedList::Node *node = nullptr,
                      FrequencyBucket *frequencyBucket = nullptr)
            : entryNode(node), bucket(frequencyBucket) {}
    };

    std::size_t capacity_;
    std::size_t size_;
    HashTable<EntryLocation> index_;
    FrequencyBucket *firstBucket_;
    std::size_t minFrequency_;

    FrequencyBucket *createFirstBucket(std::size_t frequency)
    {
        FrequencyBucket *bucket = new FrequencyBucket(frequency);
        bucket->next = firstBucket_;

        if (firstBucket_ != nullptr)
            firstBucket_->prev = bucket;

        firstBucket_ = bucket;
        updateMinimumFrequency();
        return bucket;
    }

    FrequencyBucket *createBucketAfter(FrequencyBucket *previous, std::size_t frequency)
    {
        FrequencyBucket *bucket = new FrequencyBucket(frequency);
        bucket->prev = previous;
        bucket->next = previous->next;

        if (previous->next != nullptr)
            previous->next->prev = bucket;

        previous->next = bucket;
        return bucket;
    }

    void deleteEmptyBucket(FrequencyBucket *bucket)
    {
        if (bucket == nullptr || !bucket->entries.empty())
            return;

        if (bucket->prev != nullptr)
            bucket->prev->next = bucket->next;
        else
            firstBucket_ = bucket->next;

        if (bucket->next != nullptr)
            bucket->next->prev = bucket->prev;

        delete bucket;
        updateMinimumFrequency();
    }

    void updateMinimumFrequency()
    {
        minFrequency_ = (firstBucket_ == nullptr) ? 0 : firstBucket_->frequency;
    }

    // Moves an entry from frequency f to f+1.
    // Safe to update *location in place because index_ is not structurally
    // modified (no insert/remove/rehash) during promotion.
    void promote(EntryLocation *location)
    {
        if (location == nullptr || location->entryNode == nullptr ||
            location->bucket == nullptr)
            return;

        FrequencyBucket *oldBucket = location->bucket;
        DoublyLinkedList::Node *oldNode = location->entryNode;

        if (oldBucket->frequency == std::numeric_limits<std::size_t>::max())
        {
            oldBucket->entries.moveToFront(oldNode);
            return;
        }

        const std::size_t newFrequency = oldBucket->frequency + 1;
        FrequencyBucket *newBucket =
            (oldBucket->next != nullptr && oldBucket->next->frequency == newFrequency)
                ? oldBucket->next
                : createBucketAfter(oldBucket, newFrequency);

        // Copy before erasing oldNode so references remain valid.
        const std::string savedKey = oldNode->key;
        const std::string savedValue = oldNode->data;

        DoublyLinkedList::Node *newNode =
            newBucket->entries.pushFront(savedKey, savedValue);

        location->entryNode = newNode;
        location->bucket = newBucket;

        oldBucket->entries.erase(oldNode);
        if (oldBucket->entries.empty())
            deleteEmptyBucket(oldBucket);
    }

    bool evictLeastFrequentlyUsed(std::string *evictedKey)
    {
        if (firstBucket_ == nullptr)
            return false;

        FrequencyBucket *bucket = firstBucket_;
        DoublyLinkedList::Node *victim = bucket->entries.tail();
        if (victim == nullptr)
            return false;

        const std::string victimKey = victim->key;
        if (!index_.remove(victimKey))
            return false;

        if (evictedKey != nullptr)
            *evictedKey = victimKey;

        bucket->entries.erase(victim);
        --size_;

        if (bucket->entries.empty())
            deleteEmptyBucket(bucket);

        return true;
    }

public:
    explicit LFUCache(std::size_t capacity)
        : capacity_(capacity),
          size_(0),
          index_(16),
          firstBucket_(nullptr),
          minFrequency_(0)
    {
    }

    ~LFUCache() override
    {
        clear();
    }

    LFUCache(const LFUCache &) = delete;
    LFUCache &operator=(const LFUCache &) = delete;

    bool get(const std::string &key, std::string &value) override
    {
        EntryLocation *location = index_.find(key);
        if (location == nullptr || location->entryNode == nullptr ||
            location->bucket == nullptr)
            return false;

        value = location->entryNode->data;
        promote(location);
        return true;
    }

    void put(const std::string &key, const std::string &value,
             std::string *evictedKey = nullptr) override
    {
        if (evictedKey != nullptr)
            evictedKey->clear();

        if (capacity_ == 0)
            return;

        EntryLocation *existing = index_.find(key);
        if (existing != nullptr)
        {
            if (existing->entryNode == nullptr || existing->bucket == nullptr)
                return;

            existing->entryNode->data = value;
            promote(existing);
            return;
        }

        if (size_ == capacity_ && !evictLeastFrequentlyUsed(evictedKey))
            return;

        FrequencyBucket *bucket =
            (firstBucket_ != nullptr && firstBucket_->frequency == 1)
                ? firstBucket_
                : createFirstBucket(1);

        DoublyLinkedList::Node *node = bucket->entries.pushFront(key, value);

        if (!index_.insert(key, EntryLocation(node, bucket)))
        {
            bucket->entries.erase(node);
            if (bucket->entries.empty())
                deleteEmptyBucket(bucket);
            return;
        }

        ++size_;
        updateMinimumFrequency();
    }

    bool remove(const std::string &key) override
    {
        EntryLocation *location = index_.find(key);
        if (location == nullptr || location->entryNode == nullptr ||
            location->bucket == nullptr)
            return false;

        // Copy pointers before index_.remove frees the hash table node.
        FrequencyBucket *bucket = location->bucket;
        DoublyLinkedList::Node *node = location->entryNode;

        if (!index_.remove(key))
            return false;

        bucket->entries.erase(node);
        --size_;

        if (bucket->entries.empty())
            deleteEmptyBucket(bucket);

        return true;
    }

    bool contains(const std::string &key) const override
    {
        return index_.contains(key);
    }

    std::size_t size() const override { return size_; }
    std::size_t capacity() const override { return capacity_; }
    std::size_t minFrequency() const { return minFrequency_; }

    std::size_t frequencyOf(const std::string &key) const
    {
        const EntryLocation *location = index_.find(key);
        if (location == nullptr || location->bucket == nullptr)
            return 0;
        return location->bucket->frequency;
    }

    void clear() override
    {
        index_.clear();

        FrequencyBucket *current = firstBucket_;
        while (current != nullptr)
        {
            FrequencyBucket *next = current->next;
            delete current;
            current = next;
        }

        firstBucket_ = nullptr;
        size_ = 0;
        minFrequency_ = 0;
    }

    // Full structural consistency check used by tests and diagnostics.
    bool validate() const
    {
        if (size_ != index_.size() || size_ > capacity_)
            return false;

        if (size_ == 0)
            return firstBucket_ == nullptr && minFrequency_ == 0 && index_.empty();

        if (firstBucket_ == nullptr || firstBucket_->prev != nullptr ||
            minFrequency_ != firstBucket_->frequency)
            return false;

        std::size_t countedEntries = 0;
        std::size_t previousFrequency = 0;
        const FrequencyBucket *previousBucket = nullptr;

        for (const FrequencyBucket *bucket = firstBucket_;
             bucket != nullptr; bucket = bucket->next)
        {
            if (bucket->prev != previousBucket || bucket->frequency == 0 ||
                bucket->frequency <= previousFrequency || bucket->entries.empty())
                return false;

            std::size_t bucketEntries = 0;
            DoublyLinkedList::Node *previousNode = nullptr;

            for (DoublyLinkedList::Node *node = bucket->entries.head();
                 node != nullptr; node = node->next)
            {
                if (node->prev != previousNode || node->owner != &bucket->entries)
                    return false;

                const EntryLocation *location = index_.find(node->key);
                if (location == nullptr || location->entryNode != node ||
                    location->bucket != bucket)
                    return false;

                previousNode = node;
                ++bucketEntries;
            }

            if (previousNode != bucket->entries.tail() ||
                bucketEntries != bucket->entries.size())
                return false;

            countedEntries += bucketEntries;
            previousFrequency = bucket->frequency;
            previousBucket = bucket;
        }

        return countedEntries == size_;
    }
};

#endif

