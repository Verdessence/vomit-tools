// SPDX-License-Identifier: GPL-3.0-or-later
//! `util/Parallel.h`'s ParallelFor: ranges of `grain` handed out to as many threads as there
//! are cores (at most 32), the calling thread one of them. Nested calls run on the caller.

use std::cell::Cell;
use std::sync::atomic::{AtomicUsize, Ordering};

thread_local! {
    static INSIDE: Cell<bool> = const { Cell::new(false) };
}

pub fn thread_count() -> usize {
    std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1).clamp(1, 32)
}

pub fn parallel_for<F>(count: usize, grain: usize, body: F)
where
    F: Fn(usize, usize) + Sync,
{
    let grain = grain.max(1);
    let inside = INSIDE.with(|c| c.get());
    let threads = if inside { 1 } else { thread_count().min(count.div_ceil(grain)) };
    if threads <= 1 {
        if count > 0 {
            body(0, count);
        }
        return;
    }
    let next = AtomicUsize::new(0);
    let work = || {
        let was = INSIDE.with(|c| c.replace(true));
        loop {
            let begin = next.fetch_add(grain, Ordering::Relaxed);
            if begin >= count {
                break;
            }
            body(begin, count.min(begin + grain));
        }
        INSIDE.with(|c| c.set(was));
    };
    std::thread::scope(|scope| {
        for _ in 1..threads {
            scope.spawn(work);
        }
        work();
    });
}

/// A slice that threads write to at places no two of them share (each luxel is one thread's).
pub struct Shared<T> {
    ptr: *mut T,
    len: usize,
}

unsafe impl<T: Send> Send for Shared<T> {}
unsafe impl<T: Send> Sync for Shared<T> {}

impl<T> Shared<T> {
    pub fn new(slice: &mut [T]) -> Self {
        Self { ptr: slice.as_mut_ptr(), len: slice.len() }
    }

    /// # Safety
    /// No other thread may touch `n` meanwhile.
    #[inline]
    #[allow(clippy::mut_from_ref)]
    pub unsafe fn at(&self, n: usize) -> &mut T {
        debug_assert!(n < self.len);
        unsafe { &mut *self.ptr.add(n) }
    }

    /// # Safety
    /// As `at`: no other thread writes `n` meanwhile.
    #[inline]
    pub unsafe fn get(&self, n: usize) -> &T {
        debug_assert!(n < self.len);
        unsafe { &*self.ptr.add(n) }
    }
}
