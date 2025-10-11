local BuildJobName(compiler, buildType) =
  std.format('Build with %s in %s', [compiler, buildType]);

local TestJobName(compiler, buildType) =
  std.format('Test with %s in %s', [compiler, buildType]);

local ValgrindJobName(compiler) =
  std.format('Valgrind-Test with %s', [compiler]);

local hookInterruptible(job) =
  job {
    interruptible: true,
  };

local BuildJob(compiler, buildType) =
  hookInterruptible({
    image: 'ghcr.io/cpp-kt/ubuntu:%s' % compiler,
    stage: 'build',
    script: [
      'ci-extra/build.sh Default-%s' % buildType,
    ],
    needs: [
      'Check line breaks',
      'ClangFormat',
    ],
    artifacts: {
      paths: [
        'build/Default-%s/tests' % buildType,
      ],
      expire_in: '2 hours',
    },
  });

local TestJob(compiler, buildType) =
  hookInterruptible({
    image: 'ghcr.io/cpp-kt/ubuntu:%s' % compiler,
    stage: 'test',
    needs: [
      { job: BuildJobName(compiler, buildType) },
    ],
    script: [
      'ci-extra/test.sh Default-%s' % buildType,
    ],
  });

local TestValgrindJob(compiler, buildType) =
  hookInterruptible({
    image: 'ghcr.io/cpp-kt/ubuntu:%s' % compiler,
    stage: 'test-valgrind',
    needs: [
      { job: BuildJobName(compiler, buildType) },
    ],
    script: [
      'ci-extra/test-valgrind.sh Default-%s' % buildType,
    ],
  });

local compilers = [
  'gcc-15',
  'clang-20',
];

local buildTypes = [
  'Debug',
  'SanitizedDebug',
  'RelWithDebInfo',
  'Sanitized',
  'Release',
];

{
  workflow: {
    rules: [
      {
        'if': "$CI_PIPELINE_SOURCE == 'parent_pipeline'",
      },
    ],
    auto_cancel: {
      on_job_failure: 'none',
      on_new_commit: 'interruptible',
    },
  },
} + {
  stages: [
    'format-check',
    'build',
    'test',
    'test-valgrind',
  ],
} + {
  'Check line breaks': hookInterruptible({
    stage: 'format-check',
    image: 'alpine:latest',
    script: [
      'apk add bash dos2unix git',
      'ci-extra/check-line-breaks.sh',
    ],
  }),

  ClangFormat: hookInterruptible({
    stage: 'format-check',
    image: 'silkeh/clang:20',
    script: [
      'apt-get update -qq',
      'apt-get install -y --no-install-recommends git',
      'ci-extra/check-clang-format.sh',
    ],
  }),
} + {
  [BuildJobName(compiler, buildType)]: BuildJob(compiler, buildType)
  for compiler in compilers
  for buildType in buildTypes
} + {
  [TestJobName(compiler, buildType)]: TestJob(compiler, buildType)
  for compiler in compilers
  for buildType in buildTypes
} + {
  [ValgrindJobName(compiler)]: TestValgrindJob(compiler, 'RelWithDebInfo')
  for compiler in compilers
}
