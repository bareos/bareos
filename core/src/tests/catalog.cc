/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2019-2026 Bareos GmbH & Co. KG

   This program is Free Software; you can redistribute it and/or
   modify it under the terms of version three of the GNU Affero General Public
   License as published by the Free Software Foundation, which is
   listed in the file LICENSE.

   This program is distributed in the hope that it will be useful, but
   WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
   Affero General Public License for more details.

   You should have received a copy of the GNU Affero General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
   02110-1301, USA.
*/

#include "include/bareos.h"
#include "cats/cats.h"
#include "cats/sql_pooling.h"
#include "dird/get_database_connection.h"
#include "dird/dird_conf.h"
#include "dird/dird_globals.h"
#include "dird/director_jcr_impl.h"
#include "dird/job.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "include/bareos.h"
#include "lib/parse_conf.h"
#include "lib/edit.h"
#include "lib/util.h"
#include "dird/jcr_util.h"

#include <string>
#include <string_view>
#include <vector>

using directordaemon::InitDirConfig;
using directordaemon::my_config;

class CatalogTest : public ::testing::Test {
 protected:
  std::string catalog_backend_name;
  std::string config_dir;
  std::string working_dir;

  JobControlRecord* jcr{};
  BareosDb* db{};

  void SetUp() override;
  void TearDown() override;
};

void CatalogTest::SetUp()
{
  // get environment
  {
    catalog_backend_name = getenv_std_string("DBTYPE");
    config_dir = getenv_std_string("BAREOS_CONFIG_DIR");
    working_dir = getenv_std_string("BAREOS_WORKING_DIR");

    ASSERT_EQ(catalog_backend_name, "postgresql")
        << "Environment variable DBTYPE does not contain correct database "
           "backend: "
        << "<" << catalog_backend_name << ">";
    ASSERT_FALSE(config_dir.empty())
        << "Environment variable BAREOS_CONFIG_DIR not set.";
    ASSERT_FALSE(working_dir.empty())
        << "Environment variable BAREOS_WORKING_DIR not set.";

    SetWorkingDirectory(working_dir.c_str());
  }

  // parse config
  {
    std::string path_to_config_file = std::string("configs/catalog");
    my_config = InitDirConfig(path_to_config_file.c_str(), M_ERROR_TERM);

    ASSERT_TRUE(my_config->ParseConfig());
  }

  // connect to database
  {
    jcr = directordaemon::NewDirectorJcr(my_config->GetCurrentConfiguration());
    jcr->dir_impl->res.catalog
        = (directordaemon::CatalogResource*)my_config->GetResWithName(
            directordaemon::R_CATALOG, catalog_backend_name.c_str());

    ASSERT_NE(jcr->dir_impl->res.catalog, nullptr);

    db = directordaemon::GetDatabaseConnection(jcr);

    ASSERT_NE(db, nullptr);
  }
}

void CatalogTest::TearDown()
{
  db->CloseDatabase(jcr);
  DbSqlPoolDestroy();

  if (jcr) {
    FreeJcr(jcr);
    jcr = nullptr;
  }

  if (my_config) {
    delete my_config;
    my_config = nullptr;
  }
}

TEST_F(CatalogTest, database)
{
  std::vector<char> stime;
  auto result = db->FindLastJobStartTimeForJobAndClient(jcr, "backup-bareos-fd",
                                                        "bareos-fd", stime);

  EXPECT_EQ(result, BareosDb::SqlFindResult::kEmptyResultSet)
      << "Resultset should be empty.";

  std::string client_query{
      "INSERT INTO Client "
      " (Name, Uname)"
      " VALUES( "
      "  'bareos-fd',"
      "  '19.2.4~pre1035.d5f227724 (22Nov19) "
      "Linux-5.3.11-200.fc30.x86_64,redhat,Fedora release 30 (Thirty)')"};

  ASSERT_TRUE(db->SqlExec(client_query.c_str()));

  std::string job_query{
      "INSERT INTO Job "
      " (Job, Name, Type, Level, ClientId, JobStatus, StartTime, SchedTime)"
      " VALUES( "
      "  'backup-bareos-fd.2019-11-27_15.04.49_04', "
      "  'backup-bareos-fd', "
      "  'B', "
      "  'F', "
      "   1,  "
      "  'T', "
      "  '2019-11-27 15:04:49', "
      "  '2019-11-27 15:04:48') "};

  ASSERT_TRUE(db->SqlExec(job_query.c_str()));

  result = db->FindLastJobStartTimeForJobAndClient(jcr, "backup-bareos-fd",
                                                   "bareos-fd", stime);

  ASSERT_EQ(result, BareosDb::SqlFindResult::kSuccess)
      << "Preset database entries not found.";

  time_t time_converted = static_cast<time_t>(StrToUtime(stime.data()));

  EXPECT_EQ(time_converted, StrToUtime("2019-11-27 15:04:49"));
}

TEST_F(CatalogTest, EscapeStringPreservesExplicitViewLength)
{
  constexpr char input[] = "a'bcd";

  EXPECT_EQ(db->EscapeString(jcr, std::string_view{input, 3}), "a''b");
}

// Helpers for the tests of resuming a job. Each test uses its own JobIds and
// MediaIds, so that the tests do not see each other's records.
namespace {
int Int64Handler(void* ctx, int, char** row)
{
  *static_cast<int64_t*>(ctx) = str_to_int64(row[0]);
  return 0;
}

int64_t QueryInt(BareosDb* db, const std::string& query)
{
  int64_t value = -1;
  EXPECT_TRUE(db->SqlQuery(query.c_str(), Int64Handler, &value)) << query;
  return value;
}

void AddJob(BareosDb* db, JobId_t jobid)
{
  std::string id = std::to_string(jobid);
  ASSERT_TRUE(db->SqlExec(
      ("INSERT INTO Job (JobId, Job, Name, Type, Level, JobStatus, HasCache)"
       " VALUES ("
       + id + ", 'resume-test." + id + "', 'resume-test', 'B', 'F', 'A', 1)")
          .c_str()));
}

void AddMedia(BareosDb* db,
              DBId_t mediaid,
              const std::string& status,
              uint32_t volfiles)
{
  std::string id = std::to_string(mediaid);
  ASSERT_TRUE(db->SqlExec(
      ("INSERT INTO Media (MediaId, VolumeName, MediaType, VolStatus, VolFiles)"
       " VALUES ("
       + id + ", 'resume-test-" + id + "', 'LTO', '" + status + "', "
       + std::to_string(volfiles) + ")")
          .c_str()));
}

// AddJobMedia(db, jobid, mediaid, first, last, startfile, endfile, startblock,
// endblock, volindex)
void AddJobMedia(BareosDb* db,
                 JobId_t jobid,
                 DBId_t mediaid,
                 uint32_t first,
                 uint32_t last,
                 uint32_t startfile,
                 uint32_t endfile,
                 uint32_t startblock,
                 uint32_t endblock,
                 uint32_t volindex)
{
  ASSERT_TRUE(db->SqlExec(
      ("INSERT INTO JobMedia (JobId, MediaId, FirstIndex, LastIndex,"
       " StartFile, EndFile, StartBlock, EndBlock, VolIndex) VALUES ("
       + std::to_string(jobid) + ", " + std::to_string(mediaid) + ", "
       + std::to_string(first) + ", " + std::to_string(last) + ", "
       + std::to_string(startfile) + ", " + std::to_string(endfile) + ", "
       + std::to_string(startblock) + ", " + std::to_string(endblock) + ", "
       + std::to_string(volindex) + ")")
          .c_str()));
}

void AddFile(BareosDb* db, JobId_t jobid, int32_t fileindex)
{
  ASSERT_TRUE(db->SqlExec(
      ("INSERT INTO File (JobId, FileIndex, PathId, LStat, Md5, Name) VALUES ("
       + std::to_string(jobid) + ", " + std::to_string(fileindex)
       + ", 1, '', '', 'file" + std::to_string(fileindex) + "')")
          .c_str()));
}
}  // namespace

TEST_F(CatalogTest, JobMediaFollowsHighestVolIndex)
{
  constexpr JobId_t jobid = 101;
  constexpr DBId_t mediaid = 101;
  AddJob(db, jobid);
  AddMedia(db, mediaid, "Append", 0);
  AddJobMedia(db, jobid, mediaid, 1, 10, 0, 0, 0, 10, 1);
  AddJobMedia(db, jobid, mediaid, 10, 20, 0, 0, 10, 20, 2);
  AddJobMedia(db, jobid, mediaid, 20, 30, 0, 0, 20, 30, 3);
  // resuming dropped the record in the middle
  ASSERT_TRUE(
      db->SqlExec("DELETE FROM JobMedia WHERE JobId=101 AND VolIndex=2"));

  JobMediaDbRecord jm;
  jm.JobId = jobid;
  jm.MediaId = mediaid;
  jm.FirstIndex = 30;
  jm.LastIndex = 40;
  ASSERT_TRUE(db->CreateJobmediaRecord(jcr, &jm));

  EXPECT_EQ(QueryInt(db, "SELECT MAX(VolIndex) FROM JobMedia WHERE JobId=101"),
            4);
  EXPECT_EQ(QueryInt(db,
                     "SELECT count(DISTINCT VolIndex) FROM JobMedia"
                     " WHERE JobId=101"),
            3);
}

TEST_F(CatalogTest, GetResumeJobMediaListsRecordsInWrittenOrder)
{
  constexpr JobId_t jobid = 102;
  AddJob(db, jobid);
  AddMedia(db, 102, "Full", 7);
  AddMedia(db, 103, "Append", 2);
  AddJobMedia(db, jobid, 102, 1, 5, 0, 6, 0, 99, 1);
  // a placeholder record, as written when a job got no data on a volume
  AddJobMedia(db, jobid, 103, 0, 0, 0, 0, 0, 0, 2);
  AddJobMedia(db, jobid, 103, 5, 8, 0, 1, 0, 42, 3);

  std::vector<ResumeJobMediaRecord> records;
  ASSERT_TRUE(db->GetResumeJobMedia(jcr, jobid, records));

  ASSERT_EQ(records.size(), 2u);
  EXPECT_EQ(records[0].jm.JobId, jobid);
  EXPECT_EQ(records[0].jm.MediaId, DBId_t{102});
  EXPECT_EQ(records[0].jm.FirstIndex, 1u);
  EXPECT_EQ(records[0].jm.LastIndex, 5u);
  EXPECT_EQ(records[0].jm.EndFile, 6u);
  EXPECT_EQ(records[0].jm.EndBlock, 99u);
  EXPECT_STREQ(records[0].VolumeName, "resume-test-102");
  EXPECT_STREQ(records[0].VolStatus, "Full");
  EXPECT_EQ(records[0].VolFiles, 7u);
  EXPECT_EQ(records[1].jm.MediaId, DBId_t{103});
  EXPECT_EQ(records[1].jm.FirstIndex, 5u);
  EXPECT_EQ(records[1].jm.LastIndex, 8u);
  EXPECT_EQ(records[1].jm.EndFile, 1u);
  EXPECT_EQ(records[1].jm.EndBlock, 42u);
  EXPECT_STREQ(records[1].VolStatus, "Append");
  EXPECT_GT(records[1].jm.JobMediaId, records[0].jm.JobMediaId);
}

TEST_F(CatalogTest, GetResumeJobMediaSeesOtherJobsInTheEndFile)
{
  AddJob(db, 111);
  AddJob(db, 112);
  AddMedia(db, 111, "Append", 4);
  // before the job, does not count
  AddJobMedia(db, 112, 111, 1, 3, 0, 0, 0, 10, 1);
  AddJobMedia(db, 111, 111, 1, 5, 0, 1, 11, 20, 1);
  AddJobMedia(db, 111, 111, 5, 9, 2, 3, 0, 30, 2);
  // appended to file 3 after the job
  AddJobMedia(db, 112, 111, 3, 4, 3, 3, 31, 40, 2);

  std::vector<ResumeJobMediaRecord> records;
  ASSERT_TRUE(db->GetResumeJobMedia(jcr, 111, records));

  ASSERT_EQ(records.size(), 2u);
  EXPECT_FALSE(records[0].OthersWroteIntoEndFile);
  EXPECT_TRUE(records[1].OthersWroteIntoEndFile);
}

TEST_F(CatalogTest, GetResumeJobMediaIgnoresALateRecordOfAnEarlierFile)
{
  AddJob(db, 113);
  AddJob(db, 114);
  AddMedia(db, 113, "Append", 6);
  AddJobMedia(db, 113, 113, 1, 5, 3, 4, 0, 30, 1);
  // written in front of the job's end file, but recorded afterwards
  AddJobMedia(db, 114, 113, 1, 3, 2, 3, 0, 20, 2);

  std::vector<ResumeJobMediaRecord> records;
  ASSERT_TRUE(db->GetResumeJobMedia(jcr, 113, records));

  ASSERT_EQ(records.size(), 1u);
  EXPECT_FALSE(records[0].OthersWroteIntoEndFile);
}

TEST_F(CatalogTest, GetResumeJobMediaLocatesPlaceholdersByTheirJob)
{
  AddJob(db, 115);
  AddJob(db, 116);
  AddJob(db, 117);
  AddMedia(db, 115, "Append", 6);
  AddJobMedia(db, 115, 115, 1, 5, 0, 3, 0, 30, 1);
  // started behind the job's end file
  AddJobMedia(db, 116, 115, 0, 0, 0, 0, 0, 0, 2);
  AddJobMedia(db, 116, 115, 1, 2, 4, 5, 0, 10, 3);

  std::vector<ResumeJobMediaRecord> records;
  ASSERT_TRUE(db->GetResumeJobMedia(jcr, 115, records));
  ASSERT_EQ(records.size(), 1u);
  EXPECT_FALSE(records[0].OthersWroteIntoEndFile);

  // nothing but a placeholder, the job may have written anywhere
  AddJobMedia(db, 117, 115, 0, 0, 0, 0, 0, 0, 4);
  ASSERT_TRUE(db->GetResumeJobMedia(jcr, 115, records));
  ASSERT_EQ(records.size(), 1u);
  EXPECT_TRUE(records[0].OthersWroteIntoEndFile);
}

TEST_F(CatalogTest, GetResumeJobMediaOfJobWithoutRecordsIsEmpty)
{
  std::vector<ResumeJobMediaRecord> records(1);
  ASSERT_TRUE(db->GetResumeJobMedia(jcr, 199, records));
  EXPECT_TRUE(records.empty());
}

TEST_F(CatalogTest, OtherJobsWroteFromLooksBehindThePosition)
{
  constexpr JobId_t jobid = 104;
  constexpr JobId_t other = 105;
  constexpr DBId_t mediaid = 104;
  AddJob(db, jobid);
  AddJob(db, other);
  AddMedia(db, mediaid, "Append", 6);
  AddJobMedia(db, jobid, mediaid, 1, 9, 0, 5, 0, 7, 1);
  // the other job wrote up to file 5, block 10
  AddJobMedia(db, other, mediaid, 1, 3, 5, 5, 8, 10, 1);

  bool found = false;
  ASSERT_TRUE(db->OtherJobsWroteFrom(jcr, mediaid, jobid, 4, 99, found));
  EXPECT_TRUE(found);
  ASSERT_TRUE(db->OtherJobsWroteFrom(jcr, mediaid, jobid, 5, 10, found));
  EXPECT_TRUE(found);
  ASSERT_TRUE(db->OtherJobsWroteFrom(jcr, mediaid, jobid, 5, 11, found));
  EXPECT_FALSE(found);
  ASSERT_TRUE(db->OtherJobsWroteFrom(jcr, mediaid, jobid, 6, 0, found));
  EXPECT_FALSE(found);
  // the job's own records do not count: seen from the other job, only the
  // first job's record up to file 5, block 7 does
  ASSERT_TRUE(db->OtherJobsWroteFrom(jcr, mediaid, other, 5, 8, found));
  EXPECT_FALSE(found);
  // nor do records on other volumes
  ASSERT_TRUE(db->OtherJobsWroteFrom(jcr, 999, jobid, 0, 0, found));
  EXPECT_FALSE(found);
}

TEST_F(CatalogTest, GetHighestFileIndexLooksAtFilesAndJobMedia)
{
  constexpr JobId_t jobid = 106;
  AddJob(db, jobid);
  AddMedia(db, 106, "Append", 0);

  uint32_t highest = 1;
  ASSERT_TRUE(db->GetHighestFileIndex(jcr, jobid, highest));
  EXPECT_EQ(highest, 0u);

  AddFile(db, jobid, 4);
  ASSERT_TRUE(db->GetHighestFileIndex(jcr, jobid, highest));
  EXPECT_EQ(highest, 4u);

  // the volume holds files whose attributes did not reach the catalog
  AddJobMedia(db, jobid, 106, 1, 9, 0, 0, 0, 10, 1);
  ASSERT_TRUE(db->GetHighestFileIndex(jcr, jobid, highest));
  EXPECT_EQ(highest, 9u);

  AddFile(db, jobid, 12);
  ASSERT_TRUE(db->GetHighestFileIndex(jcr, jobid, highest));
  EXPECT_EQ(highest, 12u);
}

TEST_F(CatalogTest, CountJobFilesLeavesOutDeletedFiles)
{
  constexpr JobId_t jobid = 107;
  AddJob(db, jobid);
  AddFile(db, jobid, 1);
  AddFile(db, jobid, 2);
  AddFile(db, jobid, 0);  // a deleted file
  AddFile(db, 108, 3);    // a file of another job

  uint32_t count = 0;
  ASSERT_TRUE(db->CountJobFiles(jcr, jobid, count));
  EXPECT_EQ(count, 2u);
}

TEST_F(CatalogTest, TrimJobForResumeDropsWhatIsNotSafe)
{
  constexpr JobId_t jobid = 109;
  constexpr JobId_t other = 110;
  constexpr DBId_t mediaid = 109;
  AddJob(db, jobid);
  AddJob(db, other);
  AddMedia(db, mediaid, "Append", 3);
  AddJobMedia(db, jobid, mediaid, 1, 5, 0, 1, 0, 10, 1);
  AddJobMedia(db, jobid, mediaid, 5, 9, 1, 2, 10, 20, 2);
  AddJobMedia(db, other, mediaid, 1, 9, 2, 3, 20, 30, 1);
  for (int fileindex = 1; fileindex <= 9; ++fileindex) {
    AddFile(db, jobid, fileindex);
    AddFile(db, other, fileindex);
  }
  ASSERT_TRUE(db->SqlExec(
      "INSERT INTO RestoreObject (ObjectName, RestoreObject, PluginName,"
      " JobId, FileIndex) VALUES ('kept', '', 'test', 109, 2),"
      " ('dropped', '', 'test', 109, 7), ('other', '', 'test', 110, 7)"));
  ASSERT_TRUE(db->SqlExec(
      "INSERT INTO PathVisibility (PathId, JobId) VALUES (1, 109), (1, 110)"));

  const int64_t kept_jobmedia = QueryInt(
      db, "SELECT JobMediaId FROM JobMedia WHERE JobId=109 AND VolIndex=1");
  // the job continues behind the first record, file 5 is saved again
  ASSERT_TRUE(db->TrimJobForResume(jcr, jobid, kept_jobmedia, 5));

  EXPECT_EQ(QueryInt(db, "SELECT count(*) FROM JobMedia WHERE JobId=109"), 1);
  EXPECT_EQ(QueryInt(db, "SELECT MAX(FileIndex) FROM File WHERE JobId=109"), 4);
  EXPECT_EQ(QueryInt(db, "SELECT count(*) FROM File WHERE JobId=109"), 4);
  EXPECT_EQ(QueryInt(db,
                     "SELECT count(*) FROM RestoreObject WHERE JobId=109"
                     " AND ObjectName='kept'"),
            1);
  EXPECT_EQ(QueryInt(db, "SELECT count(*) FROM RestoreObject WHERE JobId=109"),
            1);
  EXPECT_EQ(QueryInt(db, "SELECT count(*) FROM PathVisibility WHERE JobId=109"),
            0);
  EXPECT_EQ(QueryInt(db, "SELECT HasCache FROM Job WHERE JobId=109"), 0);

  // the other job on the same volume keeps everything
  EXPECT_EQ(QueryInt(db, "SELECT count(*) FROM JobMedia WHERE JobId=110"), 1);
  EXPECT_EQ(QueryInt(db, "SELECT count(*) FROM File WHERE JobId=110"), 9);
  EXPECT_EQ(QueryInt(db, "SELECT count(*) FROM RestoreObject WHERE JobId=110"),
            1);
  EXPECT_EQ(QueryInt(db, "SELECT count(*) FROM PathVisibility WHERE JobId=110"),
            1);
  EXPECT_EQ(QueryInt(db, "SELECT HasCache FROM Job WHERE JobId=110"), 1);
}
