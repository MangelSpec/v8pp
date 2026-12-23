{
	'target_defaults': {
		'include_dirs': ['.', '..', '../out/node'],
		'defines': ['V8PP_HEADER_ONLY=1'],
		'cflags_cc!': ['-fno-exceptions', '-std=gnu++17', '-std=gnu++20', '-std=c++20'],
		'cflags_cc': ['-std=c++23', '-fexceptions'],
		'msvs_settings': {
			'VCCLCompilerTool': {
				'ExceptionHandling': 1,
				'AdditionalOptions!': ['-std:c++20'],
				'AdditionalOptions': ['/std:c++latest', '/permissive-', '/Zc:__cplusplus', '/Zc:preprocessor', '/utf-8'],
			},
		},
		'xcode_settings': {
			'GCC_ENABLE_CPP_EXCEPTIONS': 'YES',
			'CLANG_CXX_LANGUAGE_STANDARD': 'c++23',
		},
	},
}
