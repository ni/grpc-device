# -*- coding: utf-8 -*-
# This file is generated from NI-RFSG API metadata version 27.0.0d9999
config = {
    'additional_headers': {
        'custom/ivi_errors.h': [
            'service.cpp'
        ]
    },
    'api_version': '27.0.0d9999',
    'c_function_prefix': 'niRFSG_',
    'c_header': 'niRFSG.h',
    'close_function': 'Close',
    'csharp_namespace': 'NationalInstruments.Grpc.NiRFSG',
    'custom_types': [
    ],
    'driver_name': 'NI-RFSG',
    'java_package': 'com.ni.grpc.nirfsg',
    'library_info': {
        'Linux': {
            '64bit': {
                'name': 'nirfsg',
                'type': 'cdll'
            }
        },
        'Windows': {
            '32bit': {
                'name': 'niRFSG.dll',
                'type': 'windll'
            },
            '64bit': {
                'name': 'niRFSG_64.dll',
                'type': 'cdll'
            }
        }
    },
    'linux_rt_support': False,
    'module_name': 'nirfsg',
    'namespace_component': 'nirfsg',
    'service_class_prefix': 'NiRFSG',
    'session_handle_parameter_name': 'vi',
    'status_ok': 'status >= 0'
}
