.. _checkpoints-chapter:

Checkpoints
===========

Usually, the information about files backed up by a job are stored into the database at the end of a **successful** job.
This results in failed or cancelled jobs not having any file information.
You cannot recover the data from these jobs via the usual restore procedure. Especially for very long running jobs with many files, this fact is unsatisfactory.
To avoid this problem, we introduced the Checkpoints feature.

Checkpoints are a way to save the progress of a backup while it is running.

When a checkpoint is executed, the files that were successfully stored in the media at that point in time will be updated in the catalog database.

Checkpoints happen after a certain amount of time set by the user using the :config:option:`storage/storage/CheckpointInterval` directive.
When the interval is too high and the backup job fails, the files that have been backed up since the last Checkpoint will be missing in the catalog.
On the other hand, updating the catalog too often will create a higher load on the system and might reduce the backup performance and clutter debug messages.
For that reason, we suggest to start with a value of 15 minutes. A reasonable range is between 1 and 30 minutes.

Checkpoints also happen on volume changes. This means that when a volume is full, or the backup has to switch to writing to another volume for some other reason, a checkpoint is triggered saving what has been written to that volume.

Based on the Checkpoints Feature, a resume of cancelled or broken Backupjobs is conceivable in the future.

The checkpoints feature is **disabled by default**.

Enabling/disabling the timed checkpoints means enabling/disabling the checkpoints on volume changes too.



.. warning::

   As the functionality of Checkpoints does not make sense with how spooling works, checkpoints are not executed on jobs using spooling, even if the checkpoints are enabled.
   The exception are the checkpoints at file marks described below.

Checkpoints at file marks
-------------------------

On tape, data is only safe once a file mark follows it, because the drive may still hold it in its buffer.
A checkpoint at a file mark therefore puts exactly the files into the catalog that are safe on the tape.
With :config:option:`sd/storage/CheckpointAtFileMark`\ =yes, the storage daemon does a checkpoint each time it writes a file mark:
when the :config:option:`sd/device/MaximumFileSize` is reached and when the volume is changed.
These checkpoints do not depend on :config:option:`sd/storage/CheckpointInterval`.

With data spooling, each despooling then ends with a file mark, and the attributes of the files despooled so far are sent to the director.
:config:option:`sd/device/MaximumFileSize` may then be larger than the spool size.

Checkpoints at file marks are **disabled by default**.

.. _resume-chapter:

Resuming interrupted backups
----------------------------

A full backup that was canceled, failed or left incomplete can be continued with the :ref:`resume <bcommandResume>` command.
The job keeps its JobId, its volume session and its start time.
So the next incremental backup takes everything that changed since the interrupted run started, also in files that run saved already.
The run time in the job report includes the pause.
The director keeps what is safe of the interrupted run: on tape the data a file mark follows, on disk everything written.
The rest is dropped from the catalog and saved again.
If the interrupted run was the last to write to its volume, the job continues there and overwrites the unsafe rest, so no space is wasted; otherwise it appends.
At most the file that was being written at the last file mark is left on the volume in part and saved again.
If the disk volume the job continues on ends before the data the catalog knows of, that data is lost; the resumed job then fails, and a new full backup is needed.
This is checked only on that volume and only while no other job writes to it. Data lost on other volumes of the interrupted run goes unnoticed; if such a volume is known to be damaged, run a new full backup instead of resuming.

Without checkpoints, the catalog only knows what the interrupted run saved if the director ended the job itself (cancel, error).
If the director itself was stopped, only the checkpoints tell what was saved; use :config:option:`sd/storage/CheckpointAtFileMark` for tape.
