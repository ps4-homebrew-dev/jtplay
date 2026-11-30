// SPDX-License-Identifier: GPL-3.0-or-later
//
// The play queue: what plays after this, in which order (shuffle, repeat),
// and a folder played as a whole.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <random>
#include <unordered_set>

#include "app.h"
#include "app_internal.h"
#include "gamepad.h"
#include "icons.h"

using namespace appdetail;

// The playable items of the play queue in play order: display order, or a
// shuffle of it that stays put for as long as the queue and the shuffle do
// (so "up next" is what really comes next).
std::string App::PlayOrderKey() const {
  const browse::Listing& entries = queue_.entries;
  return (queue_.source ? queue_.source->Key() : std::string()) + '\n' +
    queue_.id + '\n' + std::to_string(entries.size()) + '\n' +
    (entries.empty() ? std::string() : entries.front().id) + '\n' +
    (shuffle_ ? std::to_string(shuffle_seed_) : std::string("-"));
}

const std::vector<int>& App::PlayOrder() const {
  if (queue_.entries.empty()) {
    play_order_.clear();
    play_order_key_.clear();
    return play_order_;
  }
  const browse::Listing& entries = queue_.entries;
  const std::string key = PlayOrderKey();
  if (key == play_order_key_)
    return play_order_;
  play_order_key_ = key;
  play_order_.clear();
  for (size_t i = 0; i < entries.size(); i++)
    if (!entries[i].IsFolder() && !entries[i].IsImage())
      play_order_.push_back((int)i);
  if (shuffle_) {
    std::mt19937 rng(shuffle_seed_);
    std::shuffle(play_order_.begin(), play_order_.end(), rng);
  }
  return play_order_;
}

void App::SetShuffle(bool on) {
  shuffle_ = on;
  // A new shuffle each time it is turned on, with whatever is playing
  // first, so the rest of the folder all still comes after it.
  shuffle_seed_ = (uint32_t)std::rand() | 1u;
  play_order_key_.clear();
  if (on && !queue_.entries.empty()) {
    const std::string& from = launch_request_ ? launch_entry_.id : playing_.id;
    const std::vector<int>& order = PlayOrder();
    for (size_t i = 0; i < order.size(); i++) {
      if (queue_.entries[order[i]].id == from) {
        std::rotate(play_order_.begin(), play_order_.begin() + i, play_order_.begin() + i + 1);
        break;
      }
    }
  }
  SaveSettings();
}

// Finds the next (direction=+1) or previous (direction=-1) playable item
// after the one playing, in play order. Used by the track-skip keys,
// auto-advance and the "Up next" lines.
int App::NeighborIndex(int direction) const {
  if (queue_.entries.empty())
    return -1;
  const browse::Listing& entries = queue_.entries;
  const std::vector<int>& order = PlayOrder();

  // Locate the playing item by id; the selection may have moved. While a
  // launch is in flight that item is the reference, not the one on screen.
  const std::string& from = launch_request_ ? launch_entry_.id : playing_.id;
  int at = -1;
  for (size_t i = 0; i < order.size(); i++) {
    if (entries[order[i]].id == from) {
      at = (int)i;
      break;
    }
  }
  if (at < 0)
    return -1;
  int next = at + direction;
  // (Round to the first again only once there is no more to come.)
  if (repeat_ == Repeat::All && !order.empty() && (direction < 0 || queue_.next.empty()))
    next = (next + (int)order.size()) % (int)order.size();
  // Wrapped round onto itself: the only playable item. Repeat All plays it
  // again; otherwise there is no neighbour.
  if (next == at && repeat_ == Repeat::All && direction > 0)
    return order[next];
  if (next < 0 || next >= (int)order.size() || next == at)
    return -1;
  return order[next];
}

// Moving on within a folder resumes without asking: a question between
// two episodes (or tracks) would only interrupt.
bool App::PlayNeighbor(int direction) {
  const int i = NeighborIndex(direction);
  // Past the last of what is listed, with more to come: on into that, once
  // it is here. (A few pages that have nothing to play are given up on.)
  if (i < 0 && direction > 0 && !queue_.next.empty() && queue_more_empty_ < kQueueEmptyPages &&
      (launch_request_ || !playing_.id.empty())) {
    if (!queue_more_request_ || !queue_more_advance_)
      ShowToast("Loading more\u2026", icon::kMore);
    QueueLoadMore(true);
    return true;
  }
  if (i < 0)
    return false;
  const browse::Entry entry = queue_.entries[i];
  // The cursor follows along when the queue's folder is the one on screen.
  if (view_ == View::Browse && !path_.empty() && current_source_ == queue_.source &&
      path_.back().id == queue_.id) {
    const browse::Listing& listed = path_.back().entries;
    for (size_t j = 0; j < listed.size(); j++) {
      if (listed[j].id == entry.id) {
        sel_entry_ = (int)j;
        path_.back().selection = sel_entry_;
        model_.DirtyVariable("sel_entry");
        RebuildDetail();
        scroll_entries_pending_ = true;
        break;
      }
    }
  }

  int64_t start = 0;
  library::Ref ref;
  library::Progress p;
  if (IdentifyIn(entry, queue_.source, ref) &&
      library_.GetProgress(ref.source_key, ref.entry.id, p) && !p.watched)
    start = p.position;
  Launch(entry, start, true);
  launch_direction_ = direction;
  return true;
}

void App::QueueCurrentFolder() {
  DropQueueMore();
  if (path_.empty())
    queue_ = PlayQueue{};
  else
    queue_ = QueueOf(path_.back());
}

void App::DropQueueMore() {
  if (queue_more_cancel_)
    net::Cancel(queue_more_cancel_);
  queue_more_cancel_.reset();
  queue_more_request_ = 0;
  queue_more_advance_ = false;
}

App::PlayQueue App::QueueOf(const BrowseLevel& level) const {
  PlayQueue q{current_source_, level.id, level.entries};
  q.next = level.next;
  q.query = level.query;
  q.folder = level.folder;
  return q;
}

void App::QueueLoadMore(bool advance) {
  if (queue_.next.empty() || !queue_.source)
    return;
  if (advance)
    queue_more_advance_ = true;
  if (queue_more_request_)
    return; // on its way already
  const uint32_t request = queue_more_request_ = ++queue_more_counter_;
  if (queue_more_request_ == 0)
    queue_more_request_ = ++queue_more_counter_; // (0 is "none")
  const net::CancelToken cancel = queue_more_cancel_ = net::MakeCancelToken();
  const browse::SourcePtr source = queue_.source;
  const std::string id = queue_.id, cursor = queue_.next;
  const std::string query = queue_.query, folder = queue_.folder;

  PostTask(Lane::Browse, [this, request, cancel, source, id, cursor, query, folder] {
    browse::Listing result;
    std::string next, error;
    {
      net::CancelScope scope(cancel);
      if (!net::Cancelled()) {
        if (query.empty())
          source->BrowsePage(id, cursor, result, next, error);
        else if (!source->SearchPage(folder, query, cursor, result, next, error) && error.empty())
          error = "the search failed";
      }
    }
    Reply([this, request, source, id, cursor, query, result = std::move(result), next,
           error]() mutable {
      if (request != queue_more_request_)
        return;
      queue_more_request_ = 0;
      queue_more_cancel_.reset();
      const bool play_on = queue_more_advance_;
      queue_more_advance_ = false;
      // Still the queue it was fetched for: not another folder started
      // meanwhile, nor this one's next page fetched some other way.
      if (queue_.source != source || queue_.id != id || queue_.query != query ||
          queue_.next != cursor)
        return;
      // Waiting at the end of an item (not over something still playing,
      // nor a launch since): with nothing to go on to, the player stops.
      const auto stop_if_ended = [this] {
        if (bind_watching_ && !launch_request_ && !player_->IsPlaying())
          StopPlayback();
      };
      if (!error.empty()) {
        if (play_on) {
          ShowToast(error, icon::kWarning);
          stop_if_ended();
        }
        return;
      }

      // Added on behind what is there (whatever the order on screen: it
      // is what comes next); what is there already is left out.
      std::unordered_set<std::string> seen;
      for (const browse::Entry& e : queue_.entries)
        seen.insert(e.id);
      const size_t before = queue_.entries.size();
      const bool fresh_order = play_order_key_ == PlayOrderKey();
      for (const browse::Entry& e : result)
        if (seen.insert(e.id).second)
          queue_.entries.push_back(e);
      const size_t added = queue_.entries.size() - before;
      queue_.next = added == 0 && next == cursor ? std::string() : next;
      // The play order grows the same way: shuffled, the new page is a
      // shuffle of its own after the rest, so nothing plays twice.
      if (fresh_order && added > 0) {
        std::vector<int> more;
        for (size_t i = before; i < queue_.entries.size(); i++)
          if (!queue_.entries[i].IsFolder() && !queue_.entries[i].IsImage())
            more.push_back((int)i);
        if (shuffle_) {
          std::mt19937 rng(shuffle_seed_ ^ (uint32_t)before);
          std::shuffle(more.begin(), more.end(), rng);
        }
        play_order_.insert(play_order_.end(), more.begin(), more.end());
        play_order_key_ = PlayOrderKey();
      }

      // The same folder on screen, at the same page: its list grows too.
      if (view_ == View::Browse && !path_.empty() && current_source_ == source) {
        BrowseLevel& here = path_.back();
        if (here.id == id && here.query == query && here.next == cursor) {
          const std::string keep = sel_entry_ >= 0 && sel_entry_ < (int)here.entries.size()
                                 ? here.entries[sel_entry_].id : std::string();
          std::unordered_set<std::string> listed;
          for (const browse::Entry& e : here.raw)
            listed.insert(e.id);
          for (const browse::Entry& e : result)
            if (listed.insert(e.id).second)
              here.raw.push_back(e);
          here.next = queue_.next;
          NoteSourceArt(current_source_, here.raw);
          SortLevel(here);
          here.selection = std::min(sel_entry_, std::max(0, (int)here.entries.size() - 1));
          for (size_t i = 0; i < here.entries.size() && !keep.empty(); i++)
            if (here.entries[i].id == keep)
              here.selection = (int)i;
          sel_entry_ = here.selection;
          RebuildEntryRows();
          RebuildDetail();
        }
      }

      bool playable = false;
      for (size_t i = before; i < queue_.entries.size(); i++)
        playable = playable || (!queue_.entries[i].IsFolder() && !queue_.entries[i].IsImage());
      queue_more_empty_ = playable ? 0 : queue_more_empty_ + 1;
      if (play_on) {
        if (!PlayNeighbor(+1))
          stop_if_ended();
      } else if (!playable && NeighborIndex(+1) < 0 && queue_more_empty_ < kQueueEmptyPages) {
        QueueLoadMore(false); // nothing to play on that page: the one after
      }
    });
  }, false);
}

size_t App::FolderPlayableCount() const {
  if (path_.empty())
    return 0;
  size_t n = 0;
  for (const browse::Entry& e : path_.back().entries)
    if (!e.IsFolder() && !e.IsImage())
      n++;
  return n;
}

void App::PlayFolder(bool shuffled) {
  QueueCurrentFolder();
  if (shuffled != shuffle_)
    SetShuffle(shuffled);
  else if (shuffled)
    SetShuffle(true); // a fresh shuffle
  const std::vector<int>& order = PlayOrder();
  if (order.empty())
    return;
  const browse::Entry entry = queue_.entries[order.front()];
  sel_entry_ = order.front(); // the queue is the folder on screen
  path_.back().selection = sel_entry_;
  model_.DirtyVariable("sel_entry");
  RebuildDetail();
  scroll_entries_pending_ = true;
  Launch(entry, 0);
}

void App::SkipChapter(int direction) {
  const std::vector<ChapterInfo> chapters = player_->Chapters();
  const int n = (int)chapters.size();
  const int i = player_->CurrentChapter();
  if (n > 1 && player_->CanSeek()) {
    if (direction > 0 && i + 1 < n) {
      player_->SeekChapter(i + 1);
      ShowToast("Chapter " + std::to_string(i + 2) + "/" + std::to_string(n) +
                (chapters[i + 1].title.empty() ? "" : ": " + chapters[i + 1].title), icon::kNext);
      return;
    }
    if (direction < 0 && i >= 0) {
      // Back to the start of this chapter, or (just after it started) the
      // one before, as a CD player does.
      const int64_t into = player_->PositionUs() - chapters[i].start_us;
      const int target = into < 3000000 && i > 0 ? i - 1 : i;
      if (into >= 3000000 || i > 0) {
        player_->SeekChapter(target);
        ShowToast("Chapter " + std::to_string(target + 1) + "/" + std::to_string(n) +
                  (chapters[target].title.empty() ? "" : ": " + chapters[target].title), icon::kPrevious);
        return;
      }
    }
  }
  PlayNeighbor(direction);
}

void App::HandlePlaybackEnd() {
  RecordProgress(true, true);
  if (repeat_ == Repeat::One) {
    Launch(playing_, 0, true);
    return;
  }
  // A video goes on to the next episode only when that is wanted (and the
  // up-next card was not waved away).
  const bool go_on = bind_watch_audio_ || (autoplay_ && !upnext_dismissed_);
  if (go_on && PlayNeighbor(+1))
    return;
  StopPlayback();
}
