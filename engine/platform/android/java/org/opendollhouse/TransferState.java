// SPDX-License-Identifier: MPL-2.0
package org.opendollhouse;

/** Coordinates profile I/O with the game even when the launcher is recreated. */
final class TransferState {
    static final class Result {
        final String message, profile, patches;
        final boolean verifyPatches;

        Result(String message, String profile, String patches, boolean verifyPatches) {
            this.message = message;
            this.profile = profile;
            this.patches = patches;
            this.verifyPatches = verifyPatches;
        }
    }

    private boolean transferring, game;
    private Result completed;

    synchronized boolean isTransferring() { return transferring; }
    synchronized boolean isGameActive() { return game; }

    synchronized boolean beginTransfer() {
        if (transferring || game || completed != null) return false;
        transferring = true;
        return true;
    }

    synchronized void finishTransfer(Result result) {
        completed = result;
        transferring = false;
    }

    synchronized Result takeResult() {
        Result result = completed;
        completed = null;
        return result;
    }

    synchronized boolean reserveGame() {
        if (transferring || game || completed != null) return false;
        game = true;
        return true;
    }

    synchronized boolean attachGame() {
        if (transferring) return false;
        game = true;
        return true;
    }

    synchronized void finishGame() { game = false; }
}
